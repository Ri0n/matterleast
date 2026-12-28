// Windows domain lookup adapted from MatterFlow (see LICENSES/MatterFlow-MIT.txt).
#include "ActiveDirectory.h"
#ifdef MATTERLEAST_HAS_DIRECTORY
#include "Backend.h"
#include "types/BackendUser.h"
#include "DirectoryPolicy.h"
#include "options/MLOptions.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QPointer>
#include <QQueue>
#include <QThreadPool>
#include <QSet>
#include <QRunnable>
#include <vector>
#include <string>
#ifdef Q_OS_WIN
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <sspi.h>
#include <secext.h>
#include <lm.h>
#include <dsgetdc.h>
#include <winldap.h>
#else
#include "plugins/PluginManager.h"
#include "plugins/api/DirectoryProviderInterface.h"
#endif

namespace Mattermost {
namespace {
using Entry = ActiveDirectory::Entry;
struct Result {
    QString domain;
    QList<Entry> rows;
    bool byMail = false;
};

#ifdef Q_OS_WIN
QString current(EXTENDED_NAME_FORMAT format)
{
    WCHAR buffer[1024];
    ULONG length = 1024;
    return GetUserNameExW(format, buffer, &length) ? QString::fromWCharArray(buffer) : QString();
}

QString attribute(LDAP* ld, LDAPMessage* row, const wchar_t* key)
{
    auto values = ldap_get_valuesW(ld, row, const_cast<PWCHAR>(key));
    if (!values) return {};
    QString value;
    if (values[0] && !values[1]) value = QString::fromWCharArray(values[0]).simplified();
    ldap_value_freeW(values);
    return value.left(180);
}

Result lookup(const QString& expected, QString filter, bool full, bool search,
              const std::atomic_bool& canceled, const QString& mail)
{
    const QString domain = current(NameCanonical).section('/', 0, 0).toLower();
    if (!DirectoryPolicy::dns(domain) || (!expected.isEmpty() && expected != domain)) return {};
    QString own;
    if (filter.isEmpty()) {
        own = current(NameSamCompatible).section('\\', 1);
        filter = DirectoryPolicy::exact({own});
        if (filter.isEmpty()) return {};
    } else if (expected.isEmpty()) return {};

    PDOMAIN_CONTROLLER_INFOW dc = nullptr;
    if (DsGetDcNameW(nullptr, domain.toStdWString().c_str(), nullptr, nullptr,
                     DS_DIRECTORY_SERVICE_REQUIRED | DS_RETURN_DNS_NAME | DS_IP_REQUIRED | DS_IS_DNS_NAME,
                     &dc) != ERROR_SUCCESS || !dc) return {};
    const auto host = QString::fromWCharArray(dc->DomainControllerName).toLower().mid(2);
    const auto found = QString::fromWCharArray(dc->DomainName).toLower();
    NetApiBufferFree(dc);
    if (canceled || found != domain || !DirectoryPolicy::dns(host)
        || !host.endsWith(QLatin1Char('.') + domain)) return {};

    auto server = host.toStdWString();
    std::unique_ptr<LDAP, decltype(&ldap_unbind)> connection(ldap_sslinitW(server.data(), 636, 1), ldap_unbind);
    auto ld = connection.get();
    ULONG version = LDAP_VERSION3, sendTimeout = 4, ssl = 0, referrals = 1;
    LDAP_TIMEVAL timeout{4, 0};
    if (!ld || ldap_set_optionW(ld, LDAP_OPT_PROTOCOL_VERSION, &version)
        || ldap_set_optionW(ld, LDAP_OPT_REFERRALS, nullptr)
        || ldap_set_optionW(ld, LDAP_OPT_AUTO_RECONNECT, nullptr)
        || ldap_set_optionW(ld, LDAP_OPT_SEND_TIMEOUT, &sendTimeout)
        || ldap_connect(ld, &timeout)
        || ldap_get_optionW(ld, LDAP_OPT_SSL, &ssl) || !ssl
        || ldap_get_optionW(ld, LDAP_OPT_REFERRALS, &referrals) || referrals
        || canceled || ldap_bind_sW(ld, nullptr, nullptr, LDAP_AUTH_NEGOTIATE) || canceled)
        return {};

    auto base = (QStringLiteral("DC=") + domain.split('.').join(QStringLiteral(",DC="))).toStdWString();
    auto query = filter.toStdWString();
    std::vector<std::wstring> keys{L"sAMAccountName", L"displayName", L"cn", L"description"};
    if (full) keys.insert(keys.end(), {L"title", L"department", L"company", L"l",
                                      L"physicalDeliveryOfficeName", L"telephoneNumber", L"mail", L"manager"});
    std::vector<PWCHAR> attrs;
    for (auto& key : keys) attrs.push_back(key.data());
    attrs.push_back(nullptr);
    LDAPMessage* raw = nullptr;
    const ULONG status = ldap_search_ext_sW(ld, base.data(), LDAP_SCOPE_SUBTREE, query.data(),
        attrs.data(), 0, nullptr, nullptr, &timeout, search ? 10 : 7, &raw);
    std::unique_ptr<LDAPMessage, decltype(&ldap_msgfree)> page(raw, ldap_msgfree);
    if (!raw || (status != LDAP_SUCCESS && !(search && status == LDAP_SIZELIMIT_EXCEEDED))) return {};
    bool matchedMail = false;
    if (full && !mail.isEmpty() && !ldap_first_entry(ld, raw) && !canceled) {
        const auto fallback = DirectoryPolicy::byEmail(mail);
        if (!fallback.isEmpty()) {
            query = fallback.toStdWString();
            raw = nullptr;
            const auto code = ldap_search_ext_sW(ld, base.data(), LDAP_SCOPE_SUBTREE, query.data(),
                attrs.data(), 0, nullptr, nullptr, &timeout, 2, &raw);
            page.reset(raw);
            if (code != LDAP_SUCCESS || !raw || ldap_count_entries(ld, raw) != 1) return {domain, {}};
            matchedMail = true;
        }
    }
    Result result{domain, {}};
    QSet<QString> seen;
    for (auto row = ldap_first_entry(ld, raw); row; row = ldap_next_entry(ld, row)) {
        Entry entry;
        entry.login = attribute(ld, row, keys[0].c_str()).toLower();
        if (!DirectoryPolicy::validLogin(entry.login)) continue;
        if (seen.contains(entry.login)) return {};
        seen.insert(entry.login);
        entry.display = attribute(ld, row, keys[1].c_str());
        entry.common = attribute(ld, row, keys[2].c_str());
        entry.personal = DirectoryPolicy::personalName(attribute(ld, row, keys[3].c_str()));
        entry.full = full;
        if (matchedMail && attribute(ld, row, L"mail").compare(mail, Qt::CaseInsensitive) != 0)
            return {domain, {}};
        if (full && !canceled) {
            entry.details.position = attribute(ld, row, L"title");
            entry.details.department = attribute(ld, row, L"department");
            entry.details.company = attribute(ld, row, L"company");
            entry.details.city = attribute(ld, row, L"l");
            entry.details.office = attribute(ld, row, L"physicalDeliveryOfficeName");
            entry.details.phone = attribute(ld, row, L"telephoneNumber");
            entry.details.email = attribute(ld, row, L"mail");
            const auto manager = attribute(ld, row, L"manager");
            if (manager.startsWith("CN=", Qt::CaseInsensitive)
                && manager.endsWith("," + QString::fromStdWString(base), Qt::CaseInsensitive)) {
                auto dn = manager.toStdWString();
                auto active = DirectoryPolicy::activeUsers(QStringLiteral("(sAMAccountName=*)")).toStdWString();
                PWCHAR names[] = {keys[0].data(), keys[1].data(), nullptr};
                LDAPMessage* response = nullptr;
                const auto code = ldap_search_ext_sW(ld, dn.data(), LDAP_SCOPE_BASE, active.data(),
                    names, 0, nullptr, nullptr, &timeout, 1, &response);
                std::unique_ptr<LDAPMessage, decltype(&ldap_msgfree)> managerPage(response, ldap_msgfree);
                if (code == LDAP_SUCCESS && response) {
                    if (auto supervisor = ldap_first_entry(ld, response)) {
                        entry.details.manager = attribute(ld, supervisor, L"displayName");
                    }
                }
            }
        }
        result.rows.append(entry);
    }
    if (!own.isEmpty() && (seen.size() != 1 || !seen.contains(own.toLower()))) return {};
    if (matchedMail && result.rows.size() == 1) {
        result.byMail = true;
        auto& entry = result.rows.first();
        entry.details.matchedLogin = entry.login;
    }
    return result;
}

// Serialize native calls across accounts. Only the GUI thread accesses service state.
void run(ActiveDirectory* owner, const std::shared_ptr<std::atomic_bool>& canceled,
         QString domain, QString filter, bool full, bool search, std::function<void(Result)> done, QString mail = {})
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    QPointer<ActiveDirectory> guard(owner);
    pool.start(QRunnable::create([=] {
        if (*canceled) return;
        const auto result = lookup(domain, filter, full, search, *canceled, mail);
        if (*canceled) return;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [=] {
            if (guard && !*canceled) done(result);
        }, Qt::QueuedConnection);
    }));
}

#else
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
#endif

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
}

void ActiveDirectory::localIdentity(QObject* context, std::function<void(QString, QString)> done)
{
    const auto deliver = [done = std::move(done)](const QString& domain, const QString& login) {
        if (DirectoryPolicy::dns(domain) && DirectoryPolicy::validLogin(login)) done(domain, login);
    };
#ifdef Q_OS_WIN
    const QPointer<QObject> guard(context);
    QThreadPool::globalInstance()->start(QRunnable::create([guard, deliver] {
        const auto domain = current(NameCanonical).section('/', 0, 0).toLower();
        const auto login = current(NameSamCompatible).section('\\', 1);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, deliver, domain, login] {
            if (guard) deliver(domain, login);
        }, Qt::QueuedConnection);
    }));
#else
    auto* object = activeProvider();
    if (!object || object->metaObject()->indexOfMethod("currentTicket(QObject*)") < 0) return;
    auto* reply = new DirectoryReply(context);
    reply->done = [deliver, provider = QPointer<QObject>(object)](const QVariantMap& data) {
        if (provider && activeProvider() == provider.data())
            deliver(data.value("domain").toString(), data.value("login").toString());
    };
    QMetaObject::invokeMethod(object, "currentTicket", Qt::DirectConnection, Q_ARG(QObject*, reply));
#endif
}

ActiveDirectory::ActiveDirectory(Backend& session, const QString& account, const QString& identity)
    : QObject(&session), canceled(std::make_shared<std::atomic_bool>(false))
{
    if (identity.isEmpty() || account.isEmpty()) return;
    key = QStringLiteral("directory/") + QString::fromLatin1(QCryptographicHash::hash(
        account.toUtf8() + '\0' + identity.toUtf8(), QCryptographicHash::Sha256).toHex());
    auto* settings = MLOptions::instance();
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
    if (auto* manager = PluginManager::instance()) {
        connect(manager, &PluginManager::pluginActivated, this, &ActiveDirectory::syncProvider);
        connect(manager, &PluginManager::pluginDeactivated, this, &ActiveDirectory::syncProvider);
        provider = activeProvider();
    }
    if (provider)
#endif
        realm = settings->value<QString>(key + "/domain");
    allowSearch = settings->value<bool>(key + "/search");
    allowMail = settings->value<bool>(key + "/mail");
    source = settings->value<int>(key + "/source", int(DirectoryPolicy::Automatic));
    format = settings->value<int>(key + "/format", int(DirectoryPolicy::Full));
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
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
    if (service && !service->provider) return nullptr;
#endif
    return service;
}

#ifdef MATTERLEAST_DIRECTORY_PLUGIN
void ActiveDirectory::syncProvider()
{
    auto* current = activeProvider();
    if (key.isEmpty() || current == provider) return;
    provider = current;
    reset();
    if (provider) {
        realm = MLOptions::instance()->value<QString>(key + "/domain");
        emit changed();
    } else {
        emit checked(tr("The directory plugin is unavailable."));
    }
}
#endif

void ActiveDirectory::reset()
{
    ++generation;
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
    const auto replies = findChildren<DirectoryReply*>(QString(), Qt::FindDirectChildrenOnly);
    for (auto* reply : replies) {
        if (reply->done) delete reply;
    }
#endif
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
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
    if (enable && !provider) {
        emit checked(tr("The directory plugin is unavailable."));
        return;
    }
#endif
    MLOptions::instance()->setValue(key + "/domain", QString());
    reset();
    if (!enable) {
        emit checked(tr("Active Directory is off."));
        return;
    }
    run(this, canceled, {}, {}, false, false, [=](Result result) {
        if (result.domain.isEmpty()) {
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
            emit checked(tr("Cannot verify Active Directory. Check your Kerberos ticket, domain DNS and LDAPS certificate."));
#else
            emit checked(tr("Domain account or secure directory unavailable. Active Directory is off."));
#endif
            return;
        }
        realm = result.domain;
        self = result.rows.first();
        MLOptions::instance()->setValue(key + "/domain", realm);
        emit changed();
        emit checked(tr("Connected to %1 as %2").arg(realm, result.rows.first().login));
    });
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
    if (!entry || entry->expires <= now()) return {};
    return DirectoryPolicy::formatName(entry->personal, entry->display, entry->common, source, format);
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
    if (entry && entry->expires > now() && (!full || entry->full)) return;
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
            value.expires = now() + (value.login.isEmpty() ? 900000 : 14400000);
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
            row.expires = now() + 14400000;
            cache.insert(row.login, new Entry(row));
        }
        if (!logins.isEmpty()) emit changed();
        done(logins);
    });
}
}
#endif

#ifdef MATTERLEAST_DIRECTORY_PLUGIN
#include "ActiveDirectory.moc"
#endif
