// Windows domain lookup adapted from MatterFlow (see LICENSES/MatterFlow-MIT.txt).
#include "ActiveDirectory.h"
#ifdef Q_OS_WIN
#include "Backend.h"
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
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <secext.h>
#include <lm.h>
#include <dsgetdc.h>
#include <winldap.h>

namespace Mattermost {
namespace {
using Entry = ActiveDirectory::Entry;
struct Result {
    QString domain;
    QList<Entry> rows;
};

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
              const std::atomic_bool& canceled)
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
                                      L"physicalDeliveryOfficeName", L"telephoneNumber", L"mail"});
    std::vector<PWCHAR> attrs;
    for (auto& key : keys) attrs.push_back(key.data());
    attrs.push_back(nullptr);
    LDAPMessage* raw = nullptr;
    const ULONG status = ldap_search_ext_sW(ld, base.data(), LDAP_SCOPE_SUBTREE, query.data(),
        attrs.data(), 0, nullptr, nullptr, &timeout, search ? 10 : 7, &raw);
    std::unique_ptr<LDAPMessage, decltype(&ldap_msgfree)> page(raw, ldap_msgfree);
    if (!raw || (status != LDAP_SUCCESS && !(search && status == LDAP_SIZELIMIT_EXCEEDED))) return {};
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
        for (size_t i = 4; i < keys.size(); ++i) {
            const auto field = attribute(ld, row, keys[i].c_str());
            if (!field.isEmpty()) entry.details.append(field);
        }
        result.rows.append(entry);
    }
    if (!own.isEmpty() && (seen.size() != 1 || !seen.contains(own.toLower()))) return {};
    return result;
}

// Serialize native calls across accounts. Only the GUI thread accesses service state.
void run(ActiveDirectory* owner, const std::shared_ptr<std::atomic_bool>& canceled,
         QString domain, QString filter, bool full, bool search, std::function<void(Result)> done)
{
    static QThreadPool pool;
    pool.setMaxThreadCount(1);
    QPointer<ActiveDirectory> guard(owner);
    pool.start(QRunnable::create([=] {
        if (*canceled) return;
        const auto result = lookup(domain, filter, full, search, *canceled);
        if (*canceled) return;
        QMetaObject::invokeMethod(QCoreApplication::instance(), [=] {
            if (guard && !*canceled) done(result);
        }, Qt::QueuedConnection);
    }));
}

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
}

ActiveDirectory::ActiveDirectory(Backend& session, const QString& account, const QString& identity)
    : QObject(&session), canceled(std::make_shared<std::atomic_bool>(false))
{
    if (identity.isEmpty()) return;
    key = QStringLiteral("directory/") + QString::fromLatin1(QCryptographicHash::hash(
        account.toUtf8() + '\0' + identity.toUtf8(), QCryptographicHash::Sha256).toHex());
    auto* settings = MLOptions::instance();
    realm = settings->value<QString>(key + "/domain");
    allowSearch = settings->value<bool>(key + "/search");
    source = settings->value<int>(key + "/source");
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, &ActiveDirectory::flush);
    connect(&session, &Backend::sessionEnding, this, [this] {
        key.clear();
        reset();
    });
}

ActiveDirectory* ActiveDirectory::get(Backend* session)
{
    return session ? session->findChild<ActiveDirectory*>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

void ActiveDirectory::reset()
{
    ++generation;
    *canceled = true;
    canceled = std::make_shared<std::atomic_bool>(false);
    realm.clear();
    pending.clear();
    pendingProfile.clear();
    timer.stop();
    nextBatch = 0;
    busy = false;
    cache.clear();
    emit changed();
}

void ActiveDirectory::configure(bool enable, bool search, int nameSource)
{
    if (key.isEmpty()) return;
    MLOptions::instance()->setValue(key + "/domain", QString());
    reset();
    if (!enable) {
        emit checked(tr("Active Directory is off."));
        return;
    }
    run(this, canceled, {}, {}, false, false, [=](Result result) {
        if (result.domain.isEmpty()) {
            emit checked(tr("Domain account or secure directory unavailable. Active Directory is off."));
            return;
        }
        realm = result.domain;
        allowSearch = search;
        source = nameSource;
        auto* settings = MLOptions::instance();
        settings->setValue(key + "/search", search);
        settings->setValue(key + "/source", source);
        settings->setValue(key + "/domain", realm);
        emit changed();
        emit checked(tr("Connected to %1 as %2").arg(realm, result.rows.first().login));
    });
}

QString ActiveDirectory::name(const QString& login) const
{
    const auto entry = cache.object(login.toLower());
    if (!entry || entry->expires <= now()) return {};
    if (source == 1 && !entry->personal.isEmpty()) return entry->personal;
    if (source == 2) return entry->common;
    return entry->display;
}

QStringList ActiveDirectory::profile(const QString& login) const
{
    const auto entry = cache.object(login.toLower());
    if (!entry || entry->expires <= now()) return {};
    auto fields = entry->details;
    if (!name(login).isEmpty()) fields.prepend(name(login));
    return fields;
}

void ActiveDirectory::request(QString login, bool full)
{
    if (!enabled() || !DirectoryPolicy::validLogin(login)) return;
    login = login.toLower();
    const auto entry = cache.object(login);
    if (entry && entry->expires > now() && (!full || entry->full)) return;
    if (full) pendingProfile = login;
    else if (!pending.contains(login) && pending.size() < 12) pending.append(login);
    if (!busy && !timer.isActive()) timer.start(full ? 0 : 240);
}

void ActiveDirectory::flush()
{
    if (!enabled() || busy || (pending.isEmpty() && pendingProfile.isEmpty())) return;
    if (nextBatch > now()) {
        timer.start(int(qMin<qint64>(60000, nextBatch - now())) + 1);
        return;
    }
    const bool full = !pendingProfile.isEmpty();
    QStringList batch;
    if (full) {
        batch.append(pendingProfile);
        pending.removeAll(pendingProfile);
        pendingProfile.clear();
    } else {
        while (!pending.isEmpty() && batch.size() < 6) batch.append(pending.takeFirst());
    }
    busy = true;
    run(this, canceled, realm, DirectoryPolicy::exact(batch), full, false, [=](Result result) {
        busy = false;
        nextBatch = now() + (result.domain.isEmpty() ? 60000 : 3000);
        for (const auto& login : batch) {
            pending.removeAll(login);
            if (full && pendingProfile == login) pendingProfile.clear();
            if (result.domain.isEmpty()) continue;
            Entry value;
            value.full = full;
            for (const auto& row : result.rows)
                if (row.login == login) value = row;
            value.expires = now() + (value.login.isEmpty() ? 900000 : 14400000);
            cache.insert(login, new Entry(value));
        }
        if (!pending.isEmpty() || !pendingProfile.isEmpty()) timer.start(1);
        if (!result.domain.isEmpty()) emit changed();
    });
}

void ActiveDirectory::search(const QString& term, std::function<void(QStringList)> done)
{
    if (!searchable()) return;
    const auto filter = DirectoryPolicy::prefix(term, source == 1);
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
