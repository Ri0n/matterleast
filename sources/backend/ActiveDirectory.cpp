#include "ActiveDirectory.h"
#ifdef MATTERLEAST_HAS_DIRECTORY
#include "Backend.h"
#include "Storage.h"
#include "types/BackendUser.h"
#include "DirectoryPolicy.h"
#include "options/MLOptions.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include "plugins/PluginManager.h"
#include "plugins/api/DirectoryProviderInterface.h"

namespace Mattermost {
namespace {
using Entry = ActiveDirectory::Entry;
struct Result {
    QString domain;
    QList<Entry> rows;
    bool byMail = false;
};

using Provider = MatterLeast::PluginApi::DirectoryProviderInterface;

QObject* activeProvider()
{
    auto* manager = PluginManager::instance();
    if (!manager) return nullptr;
    QObject* selected = nullptr;
    for (auto* object : manager->enabledPluginObjects()) {
        if (!qobject_cast<Provider*>(object)) continue;
        if (selected) return nullptr; // Never pick a directory by plugin load order.
        selected = object;
    }
    return selected;
}

Result decode(const QVariantMap& reply, const QString& expected, bool full, bool search,
              const QString& mail)
{
    Result result;
    result.domain = reply.value("domain").toString();
    result.byMail = reply.value("byMail").toBool();
    const auto rows = reply.value("rows").toList();
    if (!DirectoryPolicy::dns(result.domain) || (!expected.isEmpty() && result.domain != expected)
        || (expected.isEmpty() && rows.size() != 1) || rows.size() > (search ? 10 : 7)
        || (result.byMail && (!full || mail.isEmpty() || rows.size() != 1))) return {};
    QSet<QString> seen;
    for (const auto& row : rows) {
        const auto fields = row.toMap();
        const auto field = [&](const char* key) {
            return fields.value(QString::fromLatin1(key)).toString().simplified().left(180);
        };
        Entry entry;
        entry.login = field("sAMAccountName").toLower();
        if (!DirectoryPolicy::validLogin(entry.login) || seen.contains(entry.login)) return {};
        seen.insert(entry.login);
        entry.display = field("displayName");
        entry.common = field("cn");
        entry.personal = DirectoryPolicy::personalName(field("description"));
        entry.full = full;
        if (result.byMail) {
            if (fields.value("mail").toString().compare(mail, Qt::CaseInsensitive)) return {};
            entry.details.matchedLogin = entry.login;
        }
        if (full) {
            entry.details.position = field("title");
            entry.details.department = field("department");
            entry.details.company = field("company");
            entry.details.city = field("l");
            entry.details.office = field("physicalDeliveryOfficeName");
            entry.details.phone = field("telephoneNumber");
            entry.details.email = field("mail");
            entry.details.manager = field("managerName");
        }
        result.rows.append(entry);
    }
    return result;
}

class DirectoryReply final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    std::function<void(const QVariantMap&)> done;
    Q_INVOKABLE void complete(const QVariantMap& reply)
    {
        auto finish = std::move(done);
        if (!finish) return;
        deleteLater();
        finish(reply);
    }
};

void run(ActiveDirectory* owner, const std::shared_ptr<std::atomic_bool>& canceled,
         QString domain, QString filter, bool full, bool search, std::function<void(Result)> done, QString mail = {})
{
    auto* provider = qobject_cast<Provider*>(activeProvider());
    if (!provider || (domain.isEmpty() != filter.isEmpty())) {
        done({});
        return;
    }
    auto* reply = new DirectoryReply(owner);
    reply->done = [=](const QVariantMap& fields) {
        if (!*canceled) done(decode(fields, domain, full, search, mail));
    };
    QVariantMap args;
    if (!domain.isEmpty()) {
        args = {{"domain", domain}, {"filter", filter}, {"full", full}, {"search", search}};
        if (full && !mail.isEmpty()) args.insert("emailFilter", DirectoryPolicy::byEmail(mail));
    }
    provider->lookup(args, reply);
}

constexpr qint64 Hour = 60 * 60 * 1000;
constexpr qint64 ProfileLifetime = 4 * Hour;
constexpr qint64 NameRefreshInterval = 24 * Hour;
constexpr qint64 NameMaxAge = 30 * NameRefreshInterval;

// Version 1 stores the four-hour profile deadline. Derive the original
// lookup time so reading or saving the sidebar never renews a name.
bool nameWithinAge(double expiry, qint64 time, qint64 maxAge)
{
    const auto fetched = expiry - ProfileLifetime;
    return fetched <= time && fetched > time - maxAge;
}

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

bool matches(const QJsonObject& data, const QString& domain, const QString& provider)
{
    return !provider.isEmpty() && DirectoryPolicy::dns(domain) && data.value("version").toInt() == 1
        && data.value("domain").toString() == domain && data.value("provider").toString() == provider
        && data.value("names").toObject().size() <= 512;
}

Entry readName(const QString& login, const QJsonObject& data, qint64 time)
{
    const double expiry = data.value("expires").toDouble();
    if (!DirectoryPolicy::validLogin(login) || !nameWithinAge(expiry, time, NameMaxAge)) return {};
    Entry entry;
    entry.login = login;
    entry.expires = qint64(expiry);
    entry.display = data.value("display").toString().simplified().left(180);
    entry.common = data.value("common").toString().simplified().left(180);
    entry.personal = DirectoryPolicy::personalName(data.value("personal").toString().left(180));
    if (entry.display.isEmpty() && entry.common.isEmpty() && entry.personal.isEmpty()) return {};
    return entry;
}
}

void ActiveDirectory::localIdentity(QObject* context, std::function<void(QString, QString)> done)
{
    const auto deliver = [done = std::move(done)](const QString& domain, const QString& login) {
        if (DirectoryPolicy::dns(domain) && DirectoryPolicy::validLogin(login)) done(domain, login);
    };
    auto* object = activeProvider();
    auto* directory = qobject_cast<Provider*>(object);
    if (!directory) return;
    auto* reply = new DirectoryReply(context);
    reply->done = [deliver, provider = QPointer<QObject>(object)](const QVariantMap& data) {
        if (provider && activeProvider() == provider.data())
            deliver(data.value("domain").toString(), data.value("login").toString());
    };
    directory->localIdentity(reply);
}

QString ActiveDirectory::settingsKey(const QString& account, const QString& identity)
{
    return QStringLiteral("directory/") + QString::fromLatin1(QCryptographicHash::hash(
        account.toUtf8() + '\0' + identity.toUtf8(), QCryptographicHash::Sha256).toHex());
}

ActiveDirectory::ActiveDirectory(Backend& session, const QString& account, const QString& identity)
    : QObject(&session), canceled(std::make_shared<std::atomic_bool>(false))
{
    if (identity.isEmpty() || account.isEmpty()) return;
    key = settingsKey(account, identity);
    auto* settings = MLOptions::instance();
    if (auto* manager = PluginManager::instance()) {
        connect(manager, &PluginManager::pluginActivated, this, &ActiveDirectory::syncProvider);
        connect(manager, &PluginManager::pluginDeactivated, this, &ActiveDirectory::syncProvider);
        provider = activeProvider();
        providerId = manager->enabledPluginId(provider);
    }
    if (provider)
        realm = settings->value<QString>(key + "/domain");
    allowSearch = settings->value<bool>(key + "/search");
    allowMail = settings->value<bool>(key + "/mail");
    source = settings->value<int>(key + "/source", int(DirectoryPolicy::Automatic));
    format = settings->value<int>(key + "/format", int(DirectoryPolicy::GivenFirst));
    session.getStorage().directory_ = this;
    observeCredentials();
    QTimer::singleShot(0, this, &ActiveDirectory::autoConnect);
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, &ActiveDirectory::flush);
    connect(&session, &Backend::sessionEnding, this, [this] {
        key.clear();
        reset();
    });
}

ActiveDirectory* ActiveDirectory::forSession(Backend* session)
{
    return session ? session->findChild<ActiveDirectory*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

ActiveDirectory* ActiveDirectory::get(Backend* session)
{
    auto* service = forSession(session);
    if (service && !service->provider) return nullptr;
    return service;
}

void ActiveDirectory::syncProvider()
{
    auto* current = activeProvider();
    if (key.isEmpty() || current == provider) return;
    provider = current;
    observeCredentials();
    providerId = current ? PluginManager::instance()->enabledPluginId(current) : QString();
    reset();
    if (provider) {
        realm = MLOptions::instance()->value<QString>(key + "/domain");
        autoConnect();
        emit changed();
    } else {
        emit checked(tr("The directory plugin is unavailable."));
    }
}

void ActiveDirectory::observeCredentials()
{
    disconnect(credentialConnection);
    // Optional QObject signal keeps existing directory providers ABI-compatible.
    if (provider && provider->metaObject()->indexOfSignal("credentialsAvailable(QString,QString)") >= 0)
        credentialConnection = connect(provider, SIGNAL(credentialsAvailable(QString,QString)),
                                       this, SLOT(credentialsAvailable(QString,QString)));
}

void ActiveDirectory::credentialsAvailable(const QString& domain, const QString& login)
{
    if (key.isEmpty() || !provider) return;
    if (!enabled()) {
        const auto* user = static_cast<Backend*>(parent())->getStorage().loginUser;
        if (user && !user->username.compare(login, Qt::CaseInsensitive)) autoConnect();
        return;
    }
    if (domain != realm) return;
    // Resume previously throttled work. Views request only missing or stale names.
    nextBatch = 0;
    if (!busy && (!pending.isEmpty() || !profiles.isEmpty())) timer.start(1);
    emit changed();
}

void ActiveDirectory::reset()
{
    ++generation;
    const auto replies = findChildren<DirectoryReply*>(QString(), Qt::FindDirectChildrenOnly);
    for (auto* reply : replies) {
        if (reply->done) delete reply;
    }
    *canceled = true;
    canceled = std::make_shared<std::atomic_bool>(false);
    realm.clear();
    self = {};
    pending.clear();
    profiles.clear();
    bindings.clear();
    timer.stop();
    nextBatch = 0;
    busy = false;
    cache.clear();
    emailProfiles.clear();
    emit changed();
}

QString ActiveDirectory::preview(int nameSource, int nameFormat) const
{
    return DirectoryPolicy::formatName(self.personal, self.display, self.common, nameSource, nameFormat);
}

void ActiveDirectory::setPreferences(int nameSource, int nameFormat, bool search, bool mail)
{
    if (key.isEmpty() || (source == nameSource && format == nameFormat
        && allowSearch == search && allowMail == mail)) return;
    ++generation;
    source = nameSource;
    format = nameFormat;
    allowSearch = search;
    if (allowMail != mail) {
        allowMail = mail;
        if (enabled()) {
            // Invalidate lookups using the old mail policy without canceling
            // an initial connection check that is still in flight.
            *canceled = true;
            canceled = std::make_shared<std::atomic_bool>(false);
            busy = false;
            timer.stop();
            nextBatch = 0;
            pending.clear();
            emailProfiles.clear();
            profiles.clear();
            cache.clear();
        }
    }
    auto* settings = MLOptions::instance();
    settings->setValue(key + "/search", search);
    settings->setValue(key + "/mail", mail);
    settings->setValue(key + "/source", source);
    settings->setValue(key + "/format", format);
    emit changed();
}

void ActiveDirectory::setConnected(bool enable)
{
    if (key.isEmpty()) return;
    if (enable && !provider) {
        emit checked(tr("The directory plugin is unavailable."));
        return;
    }
    MLOptions::instance()->setValue(key + "/domain", QString());
    reset();
    if (!enable) {
        emit checked(tr("Active Directory is off."));
        return;
    }
    probe({});
}

bool ActiveDirectory::canAutoConnect() const
{
    // An explicitly empty domain is a saved opt-out. A failed automatic
    // probe leaves the setting absent so the next login can try again.
    return !key.isEmpty() && !enabled() && !MLOptions::instance()->contains(key + "/domain");
}

void ActiveDirectory::autoConnect()
{
    if (!provider || !canAutoConnect()) return;
    const auto* user = static_cast<Backend*>(parent())->getStorage().loginUser;
    if (user && DirectoryPolicy::validLogin(user->username))
        probe(user->username.toLower());
}

void ActiveDirectory::probe(const QString& expectedLogin)
{
    run(this, canceled, {}, {}, false, false, [this, expectedLogin](Result result) {
        if (result.domain.isEmpty()) {
            if (!expectedLogin.isEmpty()) return;
#ifdef Q_OS_LINUX
            emit checked(tr("Cannot verify Active Directory. Check your Kerberos ticket, domain DNS and LDAPS certificate."));
#else
            emit checked(tr("Domain account or secure directory unavailable. Active Directory is off."));
#endif
            return;
        }
        acceptProbe(expectedLogin, result.domain, result.rows.first());
    });
}

void ActiveDirectory::acceptProbe(const QString& expectedLogin, const QString& domain, const Entry& entry)
{
    if (!expectedLogin.isEmpty() && (!canAutoConnect() || entry.login != expectedLogin)) return;
    realm = domain;
    self = entry;
    self.expires = now() + ProfileLifetime;
    cache.insert(self.login, new Entry(self));
    MLOptions::instance()->setValue(key + "/domain", realm);
    emit changed();
    emit checked(tr("Connected to %1 as %2").arg(realm, self.login));
}

QString ActiveDirectory::displayName(const BackendUser& user, bool requestName)
{
    if (!enabled() || user.delete_at) return {};
    if (user.cachedSidebarProfile) return name(user.username);
    const auto login = loginFor(user);
    if (requestName) request(login);
    return name(login);
}

QString ActiveDirectory::loginFor(const BackendUser& user) const
{
    if (user.delete_at || user.cachedSidebarProfile) return {};
    return bindings.value(user.id, user.username);
}

void ActiveDirectory::setLogin(const BackendUser& user, const QString& login)
{
    if (!enabled() || user.id.isEmpty()) return;
    if (login.isEmpty()) bindings.remove(user.id);
    else if (DirectoryPolicy::validLogin(login)) bindings.insert(user.id, login.toLower());
    else return;
    emit changed();
}

QString ActiveDirectory::name(const QString& login) const
{
    const auto entry = cache.object(login.toLower());
    if (!entry || entry->login.isEmpty() || !nameWithinAge(entry->expires, now(), NameMaxAge)) return {};
    return DirectoryPolicy::formatName(entry->personal, entry->display, entry->common, source, format);
}

QJsonObject ActiveDirectory::nameSnapshot() const
{
    if (!enabled() || providerId.isEmpty()) return {};
    const auto time = now();
    QJsonObject names;
    const auto keys = cache.keys();
    for (const auto& login : keys) {
        const auto* entry = cache.object(login);
        if (!entry || entry->login != login || !nameWithinAge(entry->expires, time, NameMaxAge)) continue;
        names.insert(login, QJsonObject{{"expires", double(entry->expires)}, {"display", entry->display},
                                      {"common", entry->common}, {"personal", entry->personal}});
    }
    if (names.isEmpty()) return {};
    return {{"version", 1}, {"provider", providerId}, {"domain", realm}, {"names", names}};
}

void ActiveDirectory::restoreNames(const QJsonObject& snapshot)
{
    if (!matches(snapshot, realm, providerId)) return;
    const auto time = now();
    const auto names = snapshot.value("names").toObject();
    for (auto it = names.begin(); it != names.end(); ++it) {
        const auto entry = readName(it.key(), it.value().toObject(), time);
        // The profile is deliberately incomplete. Opening a card still requests details.
        if (!entry.login.isEmpty()) cache.insert(entry.login, new Entry(entry));
    }
}

QString ActiveDirectory::provisionalName(const QJsonObject& snapshot, const QString& key, const QString& login)
{
    if (snapshot.isEmpty()) return {};
    auto* current = activeProvider();
    if (!current) return {};
    auto* settings = MLOptions::instance();
    if (!matches(snapshot, settings->value<QString>(key + "/domain"),
                 PluginManager::instance()->enabledPluginId(current))) return {};
    const auto entry = readName(login, snapshot.value("names").toObject().value(login).toObject(), now());
    return DirectoryPolicy::formatName(entry.personal, entry.display, entry.common,
        settings->value<int>(key + "/source", int(DirectoryPolicy::Automatic)),
        settings->value<int>(key + "/format", int(DirectoryPolicy::GivenFirst)));
}

DirectoryPolicy::Profile ActiveDirectory::profile(const BackendUser& user) const
{
    const auto login = loginFor(user).toLower();
    const Entry* entry = cache.object(login);
    if (entry && entry->login.isEmpty() && entry->expires > now()
        && allowMail && !bindings.contains(user.id)) {
        const auto fallback = emailProfiles.object(login + "/" + user.email);
        if (fallback && fallback->expires > now()) {
            entry = fallback;
        }
    }
    if (!entry || entry->expires <= now()) return {};
    auto fields = entry->details;
    fields.name = DirectoryPolicy::formatName(entry->personal, entry->display, entry->common, source);
    fields.removeDuplicates(user.first_name, user.last_name, user.nickname, user.username, user.email, user.position);
    return fields;
}

void ActiveDirectory::request(QString login, bool full, const QString& mail)
{
    if (!enabled() || !DirectoryPolicy::validLogin(login)) return;
    login = login.toLower();
    const auto entry = cache.object(login);
    if (entry) {
        const auto time = now();
        if (entry->expires > time && (!full || entry->full)) return;
        if (!full && !entry->login.isEmpty() && nameWithinAge(entry->expires, time, NameRefreshInterval))
            return;
    }
    if (full) {
        if (profiles.size() >= 12) return;
        profiles.insert(login, allowMail ? mail : QString());
    }
    else if (!pending.contains(login) && pending.size() < 12) pending.append(login);
    if (!busy && !timer.isActive()) timer.start(full ? 0 : 240);
}

void ActiveDirectory::flush()
{
    if (!enabled() || busy || (pending.isEmpty() && profiles.isEmpty())) return;
    if (nextBatch > now()) {
        timer.start(int(qMin<qint64>(60000, nextBatch - now())) + 1);
        return;
    }
    const bool full = !profiles.isEmpty();
    QString mail;
    QStringList batch;
    if (full) {
        batch.append(profiles.firstKey());
        pending.removeAll(batch.first());
        mail = profiles.take(batch.first());
    } else {
        while (!pending.isEmpty() && batch.size() < 6) batch.append(pending.takeFirst());
    }
    busy = true;
    run(this, canceled, realm, DirectoryPolicy::exact(batch), full, false, [=](Result result) {
        busy = false;
        nextBatch = now() + (result.domain.isEmpty() ? 60000 : 3000);
        for (const auto& login : batch) {
            pending.removeAll(login);
            if (full && profiles.value(login) == mail) profiles.remove(login);
            if (result.domain.isEmpty()) continue;
            Entry value;
            value.full = full;
            for (const auto& row : result.rows)
                if (row.login == login && !result.byMail) value = row;
            if (result.byMail) {
                Entry fallback = result.rows.first();
                fallback.expires = now() + 900000;
                emailProfiles.insert(login + "/" + mail, new Entry(fallback));
            }
            value.expires = now() + (value.login.isEmpty() ? 900000 : ProfileLifetime);
            cache.insert(login, new Entry(value));
        }
        if (!pending.isEmpty() || !profiles.isEmpty()) timer.start(1);
        if (!result.domain.isEmpty()) emit changed();
    }, mail);
}

void ActiveDirectory::search(const QString& term, std::function<void(QStringList)> done)
{
    if (!searchable()) return;
    const auto filter = DirectoryPolicy::prefix(term, source == DirectoryPolicy::Russian);
    if (filter.isEmpty()) return;
    static QQueue<qint64> starts;
    while (!starts.isEmpty() && starts.head() <= now() - 60000) starts.dequeue();
    if (starts.size() >= 10) return;
    starts.enqueue(now());
    run(this, canceled, realm, filter, false, true, [=](Result result) {
        QStringList logins;
        for (auto row : result.rows) {
            logins.append(row.login);
            const auto existing = cache.object(row.login);
            if (existing && existing->full && existing->expires > now()) continue;
            row.expires = now() + ProfileLifetime;
            cache.insert(row.login, new Entry(row));
        }
        if (!logins.isEmpty()) emit changed();
        done(logins);
    });
}
}

#include "ActiveDirectory.moc"
#endif
