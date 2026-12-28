// SPDX-License-Identifier: MIT
#include "Client.h"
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

    if (setenv("KRB5CCNAME", "MEMORY:empty-test-cache", 1)) return 2;
    std::atomic_bool canceled{false};
    const auto empty = lookup({}, canceled);
    if (!empty.domain.empty() || !empty.rows.empty()) return 3;
    canceled = true;
    if (!lookup({}, canceled).domain.empty()) return 4;
    std::cout << "Controller validation, missing credentials and cancellation passed.\n";
}
