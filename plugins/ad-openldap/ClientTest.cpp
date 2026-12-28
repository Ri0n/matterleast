// SPDX-License-Identifier: MIT
#include "Client.h"
#include <ldap.h>
#include <cstdlib>
#include <iostream>

int main()
{
    using namespace OpenLdapAd;
    if (!controller("dc1.unit.example.invalid", "unit.example.invalid")
        || controller("dc1.other.invalid", "unit.example.invalid")
        || controller("otherunit.example.invalid", "unit.example.invalid")
        || controller("a..unit.example.invalid", "unit.example.invalid")
        || controller("a-.unit.example.invalid", "unit.example.invalid")
        || controller("host:636/unit.example.invalid", "unit.example.invalid")
        || controller("unit.example.invalid", "unit.example.invalid")
        || controller("dc1.unit.example.invalid", "")) return 1;

    // ldap_initialize does not connect. Inspect the exact options used before bind.
    LDAP* handle = nullptr;
    if (ldap_initialize(&handle, "ldaps://dc1.unit.example.invalid:636") != LDAP_SUCCESS) return 5;
    ber_len_t maxSsf = 128;
    int cert = 0, san = 0, binding = 0;
    const bool configured = !ldap_set_option(handle, LDAP_OPT_X_SASL_SSF_MAX, &maxSsf)
        && configureLdaps(handle)
        && !ldap_get_option(handle, LDAP_OPT_X_SASL_SSF_MAX, &maxSsf) && maxSsf == 0
        && !ldap_get_option(handle, LDAP_OPT_X_TLS_REQUIRE_CERT, &cert) && cert == LDAP_OPT_X_TLS_DEMAND
        && !ldap_get_option(handle, LDAP_OPT_X_TLS_REQUIRE_SAN, &san) && san == LDAP_OPT_X_TLS_DEMAND
        && !ldap_get_option(handle, LDAP_OPT_X_SASL_CBINDING, &binding)
        && binding == LDAP_OPT_X_SASL_CBINDING_TLS_ENDPOINT;
    ldap_unbind_ext_s(handle, nullptr, nullptr);
    if (!configured) return 6;

    if (setenv("KRB5CCNAME", "MEMORY:empty-test-cache", 1)) return 2;
    std::atomic_bool canceled{false};
    const auto empty = lookup({}, canceled);
    if (!empty.domain.empty() || !empty.rows.empty()) return 3;
    canceled = true;
    if (!lookup({}, canceled).domain.empty()) return 4;
    std::cout << "LDAPS options, controller validation, missing credentials and cancellation passed.\n";
}
