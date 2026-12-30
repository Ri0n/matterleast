// SPDX-License-Identifier: MIT
#include "Client.h"
#include <krb5.h>
#include <ldap.h>
#include <sasl/sasl.h>
#include <resolv.h>
#include <arpa/nameser.h>
#include <algorithm>
#include <array>
#include <memory>

namespace OpenLdapAd {
bool configureLdaps(LDAP* handle)
{
    int version = LDAP_VERSION3, demand = LDAP_OPT_X_TLS_DEMAND, client = 0;
    int binding = LDAP_OPT_X_SASL_CBINDING_TLS_ENDPOINT;
    timeval timeout{4, 0};
    // AD rejects SASL signing or sealing on top of TLS (MS-ADTS, Using SASL).
    const ber_len_t maxSsf = 0;
    if (ldap_set_option(handle, LDAP_OPT_PROTOCOL_VERSION, &version)
        || ldap_set_option(handle, LDAP_OPT_REFERRALS, LDAP_OPT_OFF)
        || ldap_set_option(handle, LDAP_OPT_NETWORK_TIMEOUT, &timeout)
        || ldap_set_option(handle, LDAP_OPT_TIMEOUT, &timeout)
        || ldap_set_option(handle, LDAP_OPT_X_TLS_REQUIRE_CERT, &demand)
        || ldap_set_option(handle, LDAP_OPT_X_TLS_REQUIRE_SAN, &demand)
        || ldap_set_option(handle, LDAP_OPT_X_TLS_NEWCTX, &client)
        || ldap_set_option(handle, LDAP_OPT_X_SASL_NOCANON, LDAP_OPT_ON)
        || ldap_set_option(handle, LDAP_OPT_X_SASL_CBINDING, &binding)
        || ldap_set_option(handle, LDAP_OPT_X_SASL_SSF_MAX, &maxSsf))
        return false;
    return true;
}

namespace {
std::string lower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool dns(const std::string& s)
{
    if (s.empty() || s.size() > 253 || s.find('.') == s.npos) return false;
    size_t length = 0;
    char last = 0;
    for (char c : s) {
        if (c == '.') {
            if (!length || last == '-') return false;
            length = 0;
        } else {
            if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && !(c == '-' && length))
                return false;
            if (++length > 63) return false;
        }
        last = c;
    }
    return length && last != '-';
}

struct Ticket {
    krb5_context context = nullptr;
    krb5_ccache cache = nullptr;
    krb5_principal principal = nullptr;
    ~Ticket()
    {
        if (principal) krb5_free_principal(context, principal);
        if (cache) krb5_cc_close(context, cache);
        if (context) krb5_free_context(context);
    }
    bool current(std::string& domain, std::string& user, TicketInfo* info = nullptr)
    {
        if (krb5_init_context(&context) || krb5_cc_default(context, &cache)) return false;
        // A FILE cache can be resolved before the first kinit creates it.
        if (info && std::string(krb5_cc_get_type(context, cache)) == "FILE")
            info->file = krb5_cc_get_name(context, cache);
        if (krb5_cc_get_principal(context, cache, &principal)
            || krb5_princ_size(context, principal) != 1) return false;
        const auto* realm = krb5_princ_realm(context, principal);
        const auto* name = krb5_princ_component(context, principal, 0);
        domain = lower(std::string(realm->data, realm->length));
        user = lower(std::string(name->data, name->length));
        constexpr char allowed[] = "abcdefghijklmnopqrstuvwxyz0123456789";
        if (!dns(domain) || user.empty() || user.size() > 64 || user.find_first_of(allowed) != 0
            || user.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-") != user.npos) return false;
        // Never initiate discovery on a cache containing only stale credentials.
        krb5_creds match{}, found{};
        match.client = principal;
        if (krb5_build_principal_ext(context, &match.server, realm->length, realm->data,
                                     6u, "krbtgt", realm->length, realm->data, 0u)) return false;
        const auto status = krb5_cc_retrieve_cred(context, cache, 0, &match, &found);
        krb5_free_principal(context, match.server);
        if (status) return false;
        krb5_timestamp now = 0;
        const bool valid = !krb5_timeofday(context, &now) && found.times.endtime > now
            && found.times.starttime <= now && !(found.ticket_flags & TKT_FLG_INVALID);
        if (valid && info) {
            info->start = found.times.starttime;
            info->end = found.times.endtime;
        }
        krb5_free_cred_contents(context, &found);
        return valid;
    }
};

std::vector<std::string> discover(const std::string& domain)
{
    struct __res_state resolver{};
    if (res_ninit(&resolver)) return {};
    resolver.retrans = 2;
    resolver.retry = 1;
    std::array<unsigned char, 8192> data{};
    const auto query = "_ldap._tcp.dc._msdcs." + domain + ".";
    const int size = res_nquery(&resolver, query.c_str(), ns_c_in, ns_t_srv, data.data(), data.size());
    res_nclose(&resolver);
    ns_msg packet;
    if (size <= 0 || size > int(data.size()) || ns_initparse(data.data(), size, &packet)) return {};
    std::multimap<unsigned, std::string> records;
    for (int i = 0; i < ns_msg_count(packet, ns_s_an); ++i) {
        ns_rr rr;
        if (ns_parserr(&packet, ns_s_an, i, &rr) || ns_rr_type(rr) != ns_t_srv
            || ns_rr_class(rr) != ns_c_in || ns_rr_rdlen(rr) < 7) continue;
        const auto* bytes = ns_rr_rdata(rr);
        char name[NS_MAXDNAME]{};
        if (dn_expand(data.data(), data.data() + size, bytes + 6, name, sizeof name)
            != ns_rr_rdlen(rr) - 6) continue;
        const auto host = lower(name);
        if (controller(host, domain)) records.emplace(ns_get16(bytes), host);
    }
    std::vector<std::string> hosts;
    for (const auto& record : records) {
        if (hosts.empty() || hosts.front() != record.second) hosts.push_back(record.second);
        if (hosts.size() == 2) break;
    }
    return hosts;
}

struct Close {
    void operator()(LDAP* ld) const { ldap_unbind_ext_s(ld, nullptr, nullptr); }
};
using Connection = std::unique_ptr<LDAP, Close>;
// Cyrus GSSAPI may request an authorization ID. Use the authenticated
// identity, never prompt for a password or request impersonation.
int defaults(LDAP*, unsigned, void*, void* prompts)
{
    if (!prompts) return LDAP_PARAM_ERROR;
    for (auto* p = static_cast<sasl_interact_t*>(prompts); p->id != SASL_CB_LIST_END; ++p) {
        if (p->id != SASL_CB_USER) return LDAP_INAPPROPRIATE_AUTH;
        p->result = "";
        p->len = 0;
    }
    return LDAP_SUCCESS;
}

Connection connect(const std::string& host)
{
    LDAP* handle = nullptr;
    if (ldap_initialize(&handle, ("ldaps://" + host + ":636").c_str()) != LDAP_SUCCESS) return {};
    Connection ld(handle);
    if (!configureLdaps(handle)
        || ldap_sasl_interactive_bind_s(handle, nullptr, "GSSAPI", nullptr, nullptr,
                                       LDAP_SASL_QUIET, defaults, nullptr) != LDAP_SUCCESS)
        return {};
    return ld;
}

using Page = std::unique_ptr<LDAPMessage, decltype(&ldap_msgfree)>;
Page query(LDAP* ld, const std::string& base, const std::string& filter,
           std::vector<std::string>& fields, int limit, bool single = false)
{
    std::vector<char*> attrs;
    for (auto& field : fields) attrs.push_back(field.data());
    attrs.push_back(nullptr);
    LDAPMessage* raw = nullptr;
    timeval timeout{4, 0};
    int code = ldap_search_ext_s(ld, base.c_str(), single ? LDAP_SCOPE_BASE : LDAP_SCOPE_SUBTREE,
        filter.c_str(), attrs.data(), 0, nullptr, nullptr, &timeout, limit, &raw);
    Page page(raw, ldap_msgfree);
    if (code != LDAP_SUCCESS && !(limit == 10 && code == LDAP_SIZELIMIT_EXCEEDED)) page.reset();
    return page;
}

std::string attribute(LDAP* ld, LDAPMessage* entry, const std::string& field)
{
    auto values = ldap_get_values_len(ld, entry, field.c_str());
    if (!values) return {};
    std::string value;
    if (values[0] && !values[1] && values[0]->bv_len <= 4096)
        value.assign(values[0]->bv_val, values[0]->bv_len);
    ldap_value_free_len(values);
    return value.find('\0') == value.npos ? value : std::string();
}
}

bool currentTicket(std::string& domain, std::string& user, TicketInfo* info)
{
    if (info) *info = {};
    Ticket ticket;
    return ticket.current(domain, user, info);
}

bool controller(const std::string& host, const std::string& domain)
{
    return dns(domain) && dns(host) && host.size() > domain.size() + 1
        && host.compare(host.size() - domain.size() - 1, domain.size() + 1, "." + domain) == 0;
}

Result lookup(const Request& request, const std::atomic_bool& canceled)
{
    Ticket ticket;
    std::string domain, user;
    const bool check = request.filter.empty();
    if (canceled || !ticket.current(domain, user)
        || (check ? !request.domain.empty() : domain != request.domain)) return {};
    Connection connection;
    for (const auto& host : discover(domain)) {
        if (canceled) return {};
        connection = connect(host);
        if (connection) break;
    }
    LDAP* ld = connection.get();
    if (!ld || canceled) return {};
    std::string base = "DC=";
    for (char c : domain) {
        if (c == '.') base += ",DC=";
        else base += c;
    }
    const std::string active = "(&(objectCategory=person)(objectClass=user)"
        "(!(userAccountControl:1.2.840.113556.1.4.803:=2))";
    const auto filter = check ? active + "(sAMAccountName=" + user + "))" : request.filter;
    std::vector<std::string> fields{"sAMAccountName", "displayName", "cn", "description"};
    if (request.full) fields.insert(fields.end(), {"title", "department", "company", "l",
        "physicalDeliveryOfficeName", "telephoneNumber", "mail", "manager"});
    auto page = query(ld, base, filter, fields, request.search ? 10 : 7);
    if (!page || canceled) return {};
    Result result{domain, {}};
    if (!check && request.full && !request.emailFilter.empty() && !ldap_first_entry(ld, page.get())) {
        page = query(ld, base, request.emailFilter, fields, 2);
        if (!page || ldap_count_entries(ld, page.get()) != 1) return result;
        result.byMail = true;
    }
    for (auto* entry = ldap_first_entry(ld, page.get()); entry; entry = ldap_next_entry(ld, entry)) {
        if (canceled) return {};
        Row row;
        for (const auto& field : fields) row[field] = attribute(ld, entry, field);
        if (check && lower(row["sAMAccountName"]) != user) return {};
        if (request.full) {
            auto dn = row["manager"];
            row.erase("manager");
            const auto suffix = "," + lower(base);
            if (!canceled && lower(dn.substr(0, 3)) == "cn=" && dn.size() > suffix.size()
                && lower(dn.substr(dn.size() - suffix.size())) == suffix) {
                std::vector<std::string> names{"displayName"};
                auto manager = query(ld, dn, active + "(sAMAccountName=*))", names, 1, true);
                if (manager) {
                    if (auto* item = ldap_first_entry(ld, manager.get()))
                        row["managerName"] = attribute(ld, item, "displayName");
                }
            }
        }
        result.rows.push_back(std::move(row));
    }
    if (check && result.rows.size() != 1) return {};
    return result;
}
}
