// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <map>
#include <string>
#include <vector>

struct ldap;

namespace OpenLdapAd {
bool configureLdaps(ldap* handle);
struct Request {
    std::string domain, filter, emailFilter;
    bool full = false, search = false;
};
using Row = std::map<std::string, std::string>;
struct Result {
    std::string domain;
    std::vector<Row> rows;
    bool byMail = false;
};
struct TicketInfo {
    std::string file;
    long start = 0, end = 0;
};
bool currentTicket(std::string& domain, std::string& user, TicketInfo* info = nullptr);
bool controller(const std::string& host, const std::string& domain);
Result lookup(const Request& request, const std::atomic_bool& canceled);
}
