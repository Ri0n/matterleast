#include "WorkspaceLayout.h"
#include "backend/AccountIdentity.h"

#include <QJsonArray>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSet>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace Mattermost {
namespace {

bool validBaseUrl(const QUrl& url)
{
    return url.isValid() && !url.host().isEmpty() && !url.hasQuery() && !url.hasFragment()
        && !url.authority().contains(QLatin1Char('@'))
        && (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"));
}

bool validConfigurationText(const QString& text)
{
    return !text.trimmed().isEmpty() && std::none_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.category() == QChar::Other_Control || c.category() == QChar::Separator_Line
            || c.category() == QChar::Separator_Paragraph;
    });
}

} // namespace

std::optional<QStringList> WorkspaceLayout::parseMirrors(const QString& text)
{
    QStringList result;
    for (const auto& line : text.split(QLatin1Char('\n'))) {
        const QString value = line.trimmed();
        if (value.isEmpty())
            continue;
        QUrl url(value, QUrl::StrictMode);
        const bool https = url.scheme() == QStringLiteral("https");
        if (!validBaseUrl(url))
            return std::nullopt;
        if (url.port() == (https ? 443 : 80))
            url.setPort(-1);
        QString base = url.toString(QUrl::FullyEncoded);
        while (base.endsWith(QLatin1Char('/')))
            base.chop(1);
        if (!result.contains(base))
            result.append(base);
    }
    return result;
}

namespace {

// Stable content key: concurrent creation of the same query/scope on
// different devices addresses the same preference. The label is not identity.
QString savedSearchKey(const QString& teamId, const QString& terms)
{
    const auto data = QJsonDocument(QJsonArray{teamId, terms}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(32));
}

QString encodeSavedSearch(const WorkspaceLayout::SavedSearch& search)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{
        {"name", search.name}, {"terms", search.terms}, {"teamId", search.teamId}
    }).toJson(QJsonDocument::Compact));
}

bool validSavedSearchKey(const QString& key)
{
    if (key.size() != 32)
        return false;
    for (const QChar ch : key)
        if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
            || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))))
            return false;
    return true;
}

std::optional<WorkspaceLayout::SavedSearch> decodeSavedSearch(const QString& id, const QJsonValue& value)
{
    if (!validSavedSearchKey(id) || !value.isString())
        return std::nullopt;
    const auto object = QJsonDocument::fromJson(value.toString().toUtf8()).object();
    if (!object.value("name").isString() || !object.value("terms").isString()
        || !object.value("teamId").isString())
        return std::nullopt;
    WorkspaceLayout::SavedSearch search{id, object.value("name").toString().trimmed(),
        object.value("terms").toString().trimmed(), object.value("teamId").toString()};
    if (search.name.isEmpty() || search.terms.isEmpty()
        || savedSearchKey(search.teamId, search.terms) != id)
        return std::nullopt;
    return search;
}

void applySavedSearchValue(QVector<WorkspaceLayout::SavedSearch>& searches,
                           const QString& key, const QJsonValue& value)
{
    auto decoded = decodeSavedSearch(key, value);
    for (int i = 0; i < searches.size(); ++i) {
        if (searches.at(i).id != key)
            continue;
        if (decoded)
            searches[i] = *decoded;
        else if (value.isNull())
            searches.removeAt(i);
        return;
    }
    if (decoded)
        searches.append(*decoded);
}

bool reject(QString* error, const QString& reason)
{
    if (error) *error = reason;
    return false;
}

bool uniqueExistingIds(const QStringList& ids, const QSet<QString>& allowed)
{
    QSet<QString> seen;
    for (const QString& id : ids) {
        if (id.isEmpty() || !allowed.contains(id) || seen.contains(id))
            return false;
        seen.insert(id);
    }
    return true;
}

QJsonArray jsonIds(const QStringList& ids)
{
    QJsonArray result;
    for (const QString& id : ids) result.append(id);
    return result;
}

bool parseIds(const QJsonValue& value, QStringList& result)
{
    if (!value.isArray()) return false;
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString()) return false;
        result.append(item.toString());
    }
    return true;
}

bool hasString(const QJsonObject& object, const char* key)
{
    return object.value(QLatin1String(key)).isString();
}

QString remoteIdentityKey(const WorkspaceLayout::Account& account)
{
    if (!account.hasConnectionIdentity())
        return {};
    const QUrl url(account.serverBaseUrl);
    // Configuration is a plain server base URL, not a navigable link.
    if (!url.isValid() || url.hasQuery() || url.hasFragment())
        return {};
    return accountIdentityKey(account.serverBaseUrl, account.serverUserId);
}

QString accountIdentity(const WorkspaceLayout::Account& record)
{
    return record.hasConnectionIdentity()
        ? accountIdentityKey(record.serverBaseUrl, record.serverUserId)
        : QString();
}

} // namespace

const WorkspaceLayout::Account* WorkspaceLayout::account(const QString& accountId) const
{
    for (const Account& record : accounts)
        if (record.id == accountId)
            return &record;
    return nullptr;
}

bool WorkspaceLayout::saveSearch(const QString& accountId, const QString& teamId,
                                 const QString& terms, const QString& name)
{
    const QString query = terms.trimmed();
    const QString label = name.trimmed();
    if (query.isEmpty() || label.isEmpty())
        return false;
    const SavedSearch search{savedSearchKey(teamId, query), label, query, teamId};
    const QString value = encodeSavedSearch(search);
    // Conservative UTF-16 bound also satisfies Mattermost's Unicode limit.
    if (value.size() > 20000)
        return false;
    for (auto& account : accounts) {
        if (account.id != accountId)
            continue;
        if (account.savedSearches.contains(search))
            return false;
        applySavedSearchValue(account.savedSearches, search.id, value);
        account.pendingSavedSearches.insert(search.id, value);
        return true;
    }
    return false;
}

bool WorkspaceLayout::removeSavedSearch(const QString& accountId, const QString& searchId)
{
    for (auto& account : accounts) {
        if (account.id != accountId)
            continue;
        for (int i = 0; i < account.savedSearches.size(); ++i) {
            if (account.savedSearches.at(i).id == searchId) {
                account.savedSearches.removeAt(i);
                account.pendingSavedSearches.insert(searchId, QJsonValue(QJsonValue::Null));
                return true;
            }
        }
    }
    return false;
}

bool WorkspaceLayout::applySavedSearchPreferences(const QString& accountId,
                                                   const QJsonArray& preferences,
                                                   bool snapshot, bool deleted)
{
    for (auto& account : accounts) {
        if (account.id != accountId)
            continue;
        auto next = snapshot ? QVector<SavedSearch>{} : account.savedSearches;
        for (const auto& entry : preferences) {
            const auto pref = entry.toObject();
            if (pref.value("category").toString() != savedSearchCategory()
                || pref.value("user_id").toString() != account.serverUserId)
                continue;
            const auto key = pref.value("name").toString();
            if (!validSavedSearchKey(key))
                continue;
            const auto value = deleted ? QJsonValue(QJsonValue::Null) : pref.value("value");
            applySavedSearchValue(next, key, value);
        }
        // Pending local changes have priority until the server acknowledges
        // that exact write. An older snapshot/echo cannot resurrect a delete.
        for (auto it = account.pendingSavedSearches.begin(); it != account.pendingSavedSearches.end(); ++it)
            applySavedSearchValue(next, it.key(), it.value());
        if (next == account.savedSearches)
            return false;
        account.savedSearches = std::move(next);
        return true;
    }
    return false;
}

bool WorkspaceLayout::acknowledgeSavedSearch(const QString& accountId, const QString& searchId,
                                              const QJsonValue& value)
{
    for (auto& account : accounts) {
        if (account.id != accountId)
            continue;
        if (!account.pendingSavedSearches.contains(searchId)
            || account.pendingSavedSearches.value(searchId) != value)
            return false;
        account.pendingSavedSearches.remove(searchId);
        return true;
    }
    return false;
}

QStringList WorkspaceLayout::activeProfileAccountIds() const
{
    const auto* view = findView(activeViewId);
    const auto* profile = view ? findProfile(view->profileId) : nullptr;
    return profile ? profile->accountIds : QStringList{};
}

const WorkspaceLayout::Account* WorkspaceLayout::uniqueAccountForServer(const QString& serverBaseUrl) const
{
    const auto key = accountIdentityKey(serverBaseUrl, QStringLiteral("origin"));
    if (key.isEmpty()) return nullptr;
    const Account* found = nullptr;
    for (const auto& record : accounts) {
        if (accountIdentityKey(record.serverBaseUrl, QStringLiteral("origin")) != key) continue;
        if (found || !record.hasConnectionIdentity()) return nullptr;
        found = &record;
    }
    return found;
}

void WorkspaceLayout::appendIndependentAccount(const Account& record)
{
    // Only an explicit layout edit may join an existing simultaneous-login
    // profile. Adding another server does not switch the active workspace.
    accounts.append(record);
    addProfile(record.name, record.id);
    if (activeViewId.isEmpty())
        activeViewId = views.constLast().id;
}

bool WorkspaceLayout::configureAccount(const QString& id, const QString& server, const QString& login,
                                       const QString& displayName, const QStringList& mirrors)
{
    if (id.isEmpty() || server.isEmpty())
        return false;
    WorkspaceLayout next = *this;
    if (!next.account(id))
        next.appendIndependentAccount({id, displayName});
    for (auto& record : next.accounts) {
        if (record.id != id) continue;
        record.name = displayName;
        record.configuredServerBaseUrl = server;
        record.configuredLoginName = login;
        record.configuredMirrors = mirrors;
        break;
    }
    if (!next.validate()) return false;
    *this = std::move(next);
    return true;
}

bool WorkspaceLayout::removeConfiguredAccount(const QString& id)
{
    WorkspaceLayout next = *this;
    const auto record = std::find_if(next.accounts.begin(), next.accounts.end(),
                                     [&](const Account& item) { return item.id == id; });
    if (record == next.accounts.end() || record->hasConnectionIdentity() || !record->hasPendingConfiguration())
        return false;
    next.accounts.erase(record);
    if (next.accounts.isEmpty()) {
        *this = {};
        return true;
    }

    for (int p = next.profiles.size() - 1; p >= 0; --p) {
        auto& profile = next.profiles[p];
        if (profile.accountIds.removeAll(id) && profile.accountIds.isEmpty()
            && !next.removeProfile(profile.id))
            return false;
    }
    for (int i = next.views.size() - 1; i >= 0; --i) {
        auto& view = next.views[i];
        if (!view.accountIds.removeAll(id) || !view.accountIds.isEmpty()) continue;
        if (next.removeView(view.id)) continue;
        // The last view of a surviving profile lost its only visible member.
        // Keep the profile selectable without changing its connections.
        const auto* profile = next.findProfile(view.profileId);
        if (!profile || profile->accountIds.isEmpty()) return false;
        view.accountIds.append(profile->accountIds.first());
    }
    if (!next.validate()) return false;
    *this = std::move(next);
    return true;
}

QString WorkspaceLayout::upsertAuthenticatedAccount(
    const QString& serverBaseUrl, const QString& serverUserId,
    const QString& loginName, const QString& displayName, const QString& newId)
{
    if (loginName.trimmed().isEmpty() || displayName.trimmed().isEmpty())
        return {};
    const QUrl url(serverBaseUrl);
    if (!url.isValid() || url.hasQuery() || url.hasFragment())
        return {};
    const QString key = accountIdentityKey(serverBaseUrl, serverUserId);
    if (key.isEmpty())
        return {};

    WorkspaceLayout next = *this;
    for (Account& record : next.accounts) {
        if (accountIdentity(record) != key)
            continue;
        record.loginName = loginName;
        if (!next.validate())
            return {};
        const QString existingId = record.id;
        *this = std::move(next);
        return existingId;
    }

    Account record;
    record.id = newId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : newId;
    record.name = displayName;
    record.serverBaseUrl = serverBaseUrl;
    record.serverUserId = serverUserId;
    record.loginName = loginName;
    next.appendIndependentAccount(record);
    if (!next.validate())
        return {};
    *this = std::move(next);
    return record.id;
}

bool WorkspaceLayout::resolveUnconfiguredAccount(
    const QString& accountId, const QString& serverBaseUrl,
    const QString& serverUserId, const QString& loginName)
{
    if (loginName.trimmed().isEmpty())
        return false;
    WorkspaceLayout next = *this;
    for (Account& record : next.accounts) {
        if (record.id != accountId)
            continue;
        if (record.hasConnectionIdentity())
            return false;
        if (record.hasPendingConfiguration()) {
            if (record.configuredLoginName != loginName
                || accountIdentityKey(record.configuredServerBaseUrl, serverUserId)
                    != accountIdentityKey(serverBaseUrl, serverUserId))
                return false;
            record.mirrors = record.configuredMirrors;
            record.clearPendingConfiguration();
        }
        record.serverBaseUrl = serverBaseUrl;
        record.serverUserId = serverUserId;
        record.loginName = loginName;
        if (!next.validate())
            return false;
        *this = std::move(next);
        return true;
    }
    return false;
}

bool WorkspaceLayout::selectAccount(const QString& accountId)
{
    if (!account(accountId))
        return false;

    for (const View& view : views) {
        if (view.id == activeViewId && view.accountIds.contains(accountId))
            return true;
    }
    QString preferredProfile;
    for (const View& view : views)
        if (view.id == activeViewId)
            preferredProfile = view.profileId;

    for (const View& view : views) {
        if (view.profileId == preferredProfile && view.accountIds.contains(accountId))
            return selectView(view.id);
    }
    for (const View& view : views)
        if (view.accountIds.contains(accountId))
            return selectView(view.id);
    return false;
}

const WorkspaceLayout::Profile* WorkspaceLayout::findProfile(const QString& id) const
{
    for (const Profile& profile : profiles)
        if (profile.id == id) return &profile;
    return nullptr;
}

const WorkspaceLayout::View* WorkspaceLayout::findView(const QString& id) const
{
    for (const View& view : views)
        if (view.id == id) return &view;
    return nullptr;
}

QString WorkspaceLayout::addProfile(const QString& name, const QString& initialAccountId)
{
    if (!account(initialAccountId)) return {};
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profiles.append(Profile{id, name, {initialAccountId}});
    addView(id, name);
    return id;
}

QString WorkspaceLayout::addView(const QString& profileId, const QString& name)
{
    const auto* profile = findProfile(profileId);
    if (!profile || profile->accountIds.isEmpty()) return {};
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    views.append(View{id, profileId, name, {profile->accountIds.first()}});
    return id;
}

bool WorkspaceLayout::removeProfile(const QString& profileId)
{
    if (profiles.size() <= 1 || !findProfile(profileId)) return false;
    const QString id = profileId;
    for (int i = views.size() - 1; i >= 0; --i)
        if (views[i].profileId == id) views.remove(i);
    for (int i = 0; i < profiles.size(); ++i)
        if (profiles[i].id == id) { profiles.remove(i); break; }
    if (!findView(activeViewId))
        activeViewId = views.isEmpty() ? QString{} : views.first().id;
    return true;
}

bool WorkspaceLayout::removeView(const QString& viewId)
{
    const auto* view = findView(viewId);
    if (!view) return false;
    const auto profileId = view->profileId;
    const QString id = viewId;
    int count = 0;
    for (const auto& item : views)
        if (item.profileId == profileId) ++count;
    if (count <= 1) return false;
    for (int i = 0; i < views.size(); ++i)
        if (views[i].id == id) { views.remove(i); break; }
    if (activeViewId == id)
        for (const auto& item : views)
            if (item.profileId == profileId) { activeViewId = item.id; break; }
    return true;
}

bool WorkspaceLayout::setProfileMember(const QString& profileId, const QString& accountId, bool included)
{
    if (!account(accountId)) return false;
    for (auto& profile : profiles) {
        if (profile.id != profileId) continue;
        if (included) {
            if (!profile.accountIds.contains(accountId)) profile.accountIds.append(accountId);
        } else {
            profile.accountIds.removeAll(accountId);
            for (auto& view : views)
                if (view.profileId == profileId) view.accountIds.removeAll(accountId);
        }
        return true;
    }
    return false;
}

bool WorkspaceLayout::setViewMember(const QString& viewId, const QString& accountId, bool included, int position)
{
    for (auto& view : views) {
        if (view.id != viewId) continue;
        const auto* profile = findProfile(view.profileId);
        if (!profile || !profile->accountIds.contains(accountId)) return false;
        view.accountIds.removeAll(accountId);
        if (included)
            view.accountIds.insert(position < 0 ? int(view.accountIds.size())
                : qMin(position, int(view.accountIds.size())), accountId);
        return true;
    }
    return false;
}

bool WorkspaceLayout::moveProfile(const QString& profileId, int offset)
{
    if (offset != -1 && offset != 1) return false;
    for (int i = 0; i < profiles.size(); ++i) {
        if (profiles[i].id != profileId) continue;
        const int next = i + offset;
        if (next < 0 || next >= profiles.size()) return false;
        profiles.swapItemsAt(i, next);
        return true;
    }
    return false;
}

bool WorkspaceLayout::moveView(const QString& viewId, int offset)
{
    if (offset != -1 && offset != 1) return false;
    for (int i = 0; i < views.size(); ++i) {
        if (views[i].id != viewId) continue;
        for (int next = i + offset; next >= 0 && next < views.size(); next += offset)
            if (views[next].profileId == views[i].profileId) {
                views.swapItemsAt(i, next);
                return true;
            }
        return false;
    }
    return false;
}

bool WorkspaceLayout::moveViewMember(const QString& viewId, const QString& accountId, int offset)
{
    if (offset != -1 && offset != 1) return false;
    for (auto& view : views) {
        if (view.id != viewId) continue;
        const int index = view.accountIds.indexOf(accountId);
        const int next = index + offset;
        if (index < 0 || next < 0 || next >= view.accountIds.size()) return false;
        view.accountIds.swapItemsAt(index, next);
        return true;
    }
    return false;
}

bool WorkspaceLayout::validateEdit(QString* error) const
{
    for (const auto& profile : profiles)
        if (profile.name.trimmed().isEmpty() || profile.accountIds.isEmpty())
            return reject(error, QStringLiteral("Every profile needs a name and at least one connected server."));
    for (const auto& view : views)
        if (view.name.trimmed().isEmpty() || view.accountIds.isEmpty())
            return reject(error, QStringLiteral("Every view needs a name and at least one visible server."));
    return validate(error);
}

bool WorkspaceLayout::validate(QString* error) const
{
    if (accounts.isEmpty() || profiles.isEmpty() || views.isEmpty())
        return reject(error, QStringLiteral("Missing accounts, profiles or views"));

    QSet<QString> accountIds;
    QSet<QString> identities;
    for (const Account& account : accounts) {
        if (account.id.isEmpty() || account.name.isEmpty()
            || accountIds.contains(account.id))
            return reject(error, QStringLiteral("Invalid or duplicate account"));
        const bool anyIdentity = !account.serverBaseUrl.isEmpty()
            || !account.serverUserId.isEmpty() || !account.loginName.isEmpty();
        if (anyIdentity) {
            if (!account.hasConnectionIdentity() || account.loginName.trimmed().isEmpty())
                return reject(error, QStringLiteral("Incomplete account identity"));
            const QString key = remoteIdentityKey(account);
            if (key.isEmpty() || identities.contains(key))
                return reject(error, QStringLiteral("Invalid or duplicate remote account"));
            identities.insert(key);
        }
        if (account.hasPendingConfiguration() || !account.configuredLoginName.isEmpty()
            || !account.configuredMirrors.isEmpty()) {
            if (!validConfigurationText(account.id) || !validConfigurationText(account.name)
                || !validConfigurationText(account.configuredLoginName)
                || !validBaseUrl(QUrl(account.configuredServerBaseUrl, QUrl::StrictMode)))
                return reject(error, QStringLiteral("Invalid pending account configuration"));
            for (const auto& mirror : account.configuredMirrors)
                if (!validBaseUrl(QUrl(mirror, QUrl::StrictMode)))
                    return reject(error, QStringLiteral("Invalid pending server mirror"));
        }
        accountIds.insert(account.id);
    }

    QSet<QString> profileIds;
    for (const Profile& profile : profiles) {
        if (profile.id.isEmpty() || profile.name.isEmpty()
            || profileIds.contains(profile.id)
            || profile.accountIds.isEmpty()
            || !uniqueExistingIds(profile.accountIds, accountIds))
            return reject(error, QStringLiteral("Invalid profile membership"));
        profileIds.insert(profile.id);
    }

    QSet<QString> viewIds;
    QSet<QString> profilesWithViews;
    for (const View& view : views) {
        const Profile* profile = findProfile(view.profileId);
        if (view.id.isEmpty() || view.name.isEmpty() || viewIds.contains(view.id)
            || !profile || view.accountIds.isEmpty())
            return reject(error, QStringLiteral("Invalid view"));
        const QSet<QString> allowed(profile->accountIds.cbegin(),
                                    profile->accountIds.cend());
        if (!uniqueExistingIds(view.accountIds, allowed))
            return reject(error, QStringLiteral("View is not a subset of its profile"));
        if (view.directMessagesSorting != QLatin1String("recent")
            && view.directMessagesSorting != QLatin1String("alpha"))
            return reject(error, QStringLiteral("Unsupported view DM/GM sorting"));
        viewIds.insert(view.id);
        profilesWithViews.insert(view.profileId);
    }

    for (const Profile& profile : profiles) {
        if (!profilesWithViews.contains(profile.id))
            return reject(error, QStringLiteral("Profile has no view"));
    }

    if (!viewIds.contains(activeViewId))
        return reject(error, QStringLiteral("Active view does not exist"));

    if (error) error->clear();
    return true;
}

std::optional<WorkspaceLayout::Transition>
WorkspaceLayout::transitionTo(const QString& viewId) const
{
    if (!validate()) return std::nullopt;
    const View* next = findView(viewId);
    const View* current = findView(activeViewId);
    if (!next || !current) return std::nullopt;

    const Profile* nextProfile = findProfile(next->profileId);
    const Profile* oldProfile = findProfile(current->profileId);
    if (!nextProfile || !oldProfile) return std::nullopt;

    Transition transition;
    transition.targetProfileId = nextProfile->id;
    transition.targetViewId = next->id;
    transition.visibleAccountIds = next->accountIds;

    const QSet<QString> oldIds(oldProfile->accountIds.cbegin(),
                               oldProfile->accountIds.cend());
    const QSet<QString> newIds(nextProfile->accountIds.cbegin(),
                               nextProfile->accountIds.cend());
    for (const QString& id : oldProfile->accountIds)
        if (!newIds.contains(id)) transition.disconnectAccountIds.append(id);
    for (const QString& id : nextProfile->accountIds)
        if (!oldIds.contains(id)) transition.connectAccountIds.append(id);
    return transition;
}

bool WorkspaceLayout::selectView(const QString& viewId)
{
    if (!transitionTo(viewId)) return false;
    activeViewId = viewId;
    return true;
}

QByteArray WorkspaceLayout::toJson() const
{
    if (!validate()) return {};

    QJsonArray accountArray;
    for (const Account& account : accounts) {
        QJsonArray searches;
        for (const auto& search : account.savedSearches)
            searches.append(QJsonObject{{"id", search.id}, {"value", encodeSavedSearch(search)}});
        QJsonObject item{
            {QStringLiteral("id"), account.id},
            {QStringLiteral("name"), account.name},
            {QStringLiteral("mirrors"), QJsonArray::fromStringList(account.mirrors)},
            {QStringLiteral("serverBaseUrl"), account.serverBaseUrl},
            {QStringLiteral("serverUserId"), account.serverUserId},
            {QStringLiteral("loginName"), account.loginName},
            {QStringLiteral("savedSearchCache"), searches},
            {QStringLiteral("pendingSavedSearches"), account.pendingSavedSearches}};
        if (account.hasPendingConfiguration()) {
            item.insert(QStringLiteral("configuredServerBaseUrl"), account.configuredServerBaseUrl);
            item.insert(QStringLiteral("configuredLoginName"), account.configuredLoginName);
            item.insert(QStringLiteral("configuredMirrors"), jsonIds(account.configuredMirrors));
        }
        accountArray.append(item);
    }

    QJsonArray profileArray;
    for (const Profile& profile : profiles)
        profileArray.append(QJsonObject{
            {QStringLiteral("id"), profile.id},
            {QStringLiteral("name"), profile.name},
            {QStringLiteral("accountIds"), jsonIds(profile.accountIds)}});

    QJsonArray viewArray;
    for (const View& view : views)
        viewArray.append(QJsonObject{
            {QStringLiteral("id"), view.id},
            {QStringLiteral("profileId"), view.profileId},
            {QStringLiteral("name"), view.name},
            {QStringLiteral("accountIds"), jsonIds(view.accountIds)},
            {QStringLiteral("directMessagesSorting"), view.directMessagesSorting},
            {QStringLiteral("sidebarCollapsed"), view.sidebarCollapsed}});

    return QJsonDocument(QJsonObject{
        {QStringLiteral("version"), 2},
        {QStringLiteral("accounts"), accountArray},
        {QStringLiteral("profiles"), profileArray},
        {QStringLiteral("views"), viewArray},
        {QStringLiteral("activeViewId"), activeViewId}
    }).toJson(QJsonDocument::Compact);
}

std::optional<WorkspaceLayout>
WorkspaceLayout::fromJson(const QByteArray& json, QString* error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        reject(error, QStringLiteral("Invalid workspace JSON"));
        return std::nullopt;
    }
    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("version")).toInt(-1);
    if (version != 1 && version != 2) {
        reject(error, QStringLiteral("Unsupported workspace version"));
        return std::nullopt;
    }
    const QJsonValue accountsValue = root.value(QStringLiteral("accounts"));
    const QJsonValue profilesValue = root.value(QStringLiteral("profiles"));
    const QJsonValue viewsValue = root.value(QStringLiteral("views"));
    if (!accountsValue.isArray() || !profilesValue.isArray()
        || !viewsValue.isArray() || !hasString(root, "activeViewId")) {
        reject(error, QStringLiteral("Malformed workspace fields"));
        return std::nullopt;
    }

    WorkspaceLayout layout;
    layout.activeViewId = root.value(QStringLiteral("activeViewId")).toString();

    for (const QJsonValue& item : accountsValue.toArray()) {
        if (!item.isObject() || !hasString(item.toObject(), "id")
            || !hasString(item.toObject(), "name")) {
            reject(error, QStringLiteral("Malformed account"));
            return std::nullopt;
        }
        const QJsonObject object = item.toObject();
        Account account;
        account.id = object.value(QStringLiteral("id")).toString();
        account.name = object.value(QStringLiteral("name")).toString();
        if (version == 2) {
            if (!hasString(object, "serverBaseUrl")
                || !hasString(object, "serverUserId")
                || !hasString(object, "loginName")) {
                reject(error, QStringLiteral("Malformed account identity"));
                return std::nullopt;
            }
            account.serverBaseUrl = object.value(QStringLiteral("serverBaseUrl")).toString();
            for (const auto& entry : object.value(QStringLiteral("mirrors")).toArray()) {
                const auto parsed = parseMirrors(entry.toString());
                if (parsed && parsed->size() == 1 && !account.mirrors.contains(parsed->first()))
                    account.mirrors.append(parsed->first());
            }
            account.serverUserId = object.value(QStringLiteral("serverUserId")).toString();
            account.loginName = object.value(QStringLiteral("loginName")).toString();
            if (object.contains("configuredServerBaseUrl") || object.contains("configuredLoginName")
                || object.contains("configuredMirrors")) {
                account.configuredServerBaseUrl = object.value("configuredServerBaseUrl").toString();
                account.configuredLoginName = object.value("configuredLoginName").toString();
                if (!account.hasPendingConfiguration()
                    || (object.contains("configuredMirrors")
                        && !parseIds(object.value("configuredMirrors"), account.configuredMirrors))) {
                    reject(error, QStringLiteral("Malformed pending account configuration"));
                    return std::nullopt;
                }
            }
        }
        // No import of the earlier local-only bookmark format.
        const auto cache = object.value(QStringLiteral("savedSearchCache")).toArray();
        for (const auto& entry : cache) {
            const auto cachedSearch = entry.toObject();
            applySavedSearchValue(account.savedSearches, cachedSearch.value("id").toString(), cachedSearch.value("value"));
        }
        const auto pending = object.value(QStringLiteral("pendingSavedSearches")).toObject();
        for (auto it = pending.begin(); it != pending.end(); ++it) {
            if (!validSavedSearchKey(it.key())
                || (!it.value().isNull() && !decodeSavedSearch(it.key(), it.value())))
                continue;
            account.pendingSavedSearches.insert(it.key(), it.value());
            applySavedSearchValue(account.savedSearches, it.key(), it.value());
        }
        layout.accounts.append(account);
    }

    for (const QJsonValue& item : profilesValue.toArray()) {
        if (!item.isObject() || !hasString(item.toObject(), "id")
            || !hasString(item.toObject(), "name")) {
            reject(error, QStringLiteral("Malformed profile"));
            return std::nullopt;
        }
        const QJsonObject object = item.toObject();
        Profile profile;
        profile.id = object.value(QStringLiteral("id")).toString();
        profile.name = object.value(QStringLiteral("name")).toString();
        if (!parseIds(object.value(QStringLiteral("accountIds")),
                      profile.accountIds)) {
            reject(error, QStringLiteral("Malformed profile account IDs"));
            return std::nullopt;
        }
        layout.profiles.append(profile);
    }

    for (const QJsonValue& item : viewsValue.toArray()) {
        if (!item.isObject() || !hasString(item.toObject(), "id")
            || !hasString(item.toObject(), "name")
            || !hasString(item.toObject(), "profileId")) {
            reject(error, QStringLiteral("Malformed view"));
            return std::nullopt;
        }
        const QJsonObject object = item.toObject();
        View view;
        view.id = object.value(QStringLiteral("id")).toString();
        view.profileId = object.value(QStringLiteral("profileId")).toString();
        view.name = object.value(QStringLiteral("name")).toString();
        if (!parseIds(object.value(QStringLiteral("accountIds")),
                      view.accountIds)) {
            reject(error, QStringLiteral("Malformed view account IDs"));
            return std::nullopt;
        }
        // v1/v2 catalogs written before merged sidebars had no local sorting
        // preference. Missing means recent; malformed/unknown values must
        // not silently override a user's persisted choice.
        if (object.contains(QStringLiteral("directMessagesSorting"))) {
            if (!hasString(object, "directMessagesSorting")) {
                reject(error, QStringLiteral("Malformed view DM/GM sorting"));
                return std::nullopt;
            }
            view.directMessagesSorting =
                object.value(QStringLiteral("directMessagesSorting")).toString();
        }
        const auto collapsed = object.value(QStringLiteral("sidebarCollapsed"));
        if (collapsed.isObject()) {
            const auto entries = collapsed.toObject();
            for (auto it = entries.constBegin(); it != entries.constEnd(); ++it)
                if (it.value().isBool())
                    view.sidebarCollapsed.insert(it.key(), it.value());
        }
        layout.views.append(view);
    }

    if (!layout.validate(error)) return std::nullopt;
    return layout;
}

} // namespace Mattermost
