// Windows domain lookup adapted from MatterFlow (see LICENSES/MatterFlow-MIT.txt).
#include "../directory/DirectoryClient.h"
#include "../directory/DirectoryFilter.h"
#include <memory>
#include <string>
#include <vector>
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <sspi.h>
#include <secext.h>
#include <lm.h>
#include <dsgetdc.h>
#include <winldap.h>

namespace DirectoryClient {
namespace DirectoryPolicy = Mattermost::DirectoryPolicy;
namespace {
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

}

QVariantMap localIdentity()
{
    const auto domain = current(NameCanonical).section('/', 0, 0).toLower();
    const auto login = current(NameSamCompatible).section('\\', 1);
    if (!DirectoryPolicy::dns(domain) || !DirectoryPolicy::validLogin(login)) return {};
    return {{"domain", domain}, {"login", login}};
}

QVariantMap lookup(const QVariantMap& args, const std::atomic_bool& canceled)
{
    const auto expected = args.value("domain").toString();
    auto filter = args.value("filter").toString();
    if (!args.isEmpty() && (expected.isEmpty() || filter.isEmpty())) return {};
    const bool full = args.value("full").toBool();
    const bool search = args.value("search").toBool();
    const auto fallback = args.value("emailFilter").toString();
    const QString domain = current(NameCanonical).section('/', 0, 0).toLower();
    if (!DirectoryPolicy::dns(domain) || (!expected.isEmpty() && expected != domain)) return {};
    QString own;
    if (filter.isEmpty()) {
        own = current(NameSamCompatible).section('\\', 1);
        filter = DirectoryPolicy::exact({own});
        if (filter.isEmpty()) return {};
    }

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
    if (full && !fallback.isEmpty() && !ldap_first_entry(ld, raw) && !canceled) {
        query = fallback.toStdWString();
        raw = nullptr;
        const auto code = ldap_search_ext_sW(ld, base.data(), LDAP_SCOPE_SUBTREE, query.data(),
            attrs.data(), 0, nullptr, nullptr, &timeout, 2, &raw);
        page.reset(raw);
        if (code != LDAP_SUCCESS || !raw || ldap_count_entries(ld, raw) != 1) return {};
        matchedMail = true;
    }
    QVariantList rows;
    for (auto row = ldap_first_entry(ld, raw); row; row = ldap_next_entry(ld, row)) {
        if (canceled) return {};
        QVariantMap fields;
        for (const auto& key : keys) {
            if (key != L"manager")
                fields.insert(QString::fromStdWString(key), attribute(ld, row, key.c_str()));
        }
        if (full) {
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
                        fields["managerName"] = attribute(ld, supervisor, L"displayName");
                    }
                }
            }
        }
        rows.append(fields);
    }
    if (!own.isEmpty() && (rows.size() != 1
        || rows.first().toMap().value("sAMAccountName").toString().compare(own, Qt::CaseInsensitive)))
        return {};
    return {{"domain", domain}, {"rows", rows}, {"byMail", matchedMail}};
}
}
