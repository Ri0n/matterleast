// SPDX-License-Identifier: MIT
#include "Client.h"
#include "../directory/DirectoryClient.h"

namespace DirectoryClient {
QVariantMap localIdentity()
{
    std::string domain, user;
    if (!OpenLdapAd::currentTicket(domain, user)) return {};
    return {{"domain", QString::fromStdString(domain)}, {"login", QString::fromStdString(user)}};
}

QVariantMap lookup(const QVariantMap& args, const std::atomic_bool& canceled)
{
    OpenLdapAd::Request request{args.value("domain").toString().toStdString(),
        args.value("filter").toString().toStdString(), args.value("emailFilter").toString().toStdString(),
        args.value("full").toBool(), args.value("search").toBool()};
    const auto result = OpenLdapAd::lookup(request, canceled);
    if (result.domain.empty()) return {};
    QVariantList rows;
    for (const auto& row : result.rows) {
        QVariantMap fields;
        for (const auto& field : row)
            fields.insert(QString::fromStdString(field.first), QString::fromStdString(field.second));
        rows.append(fields);
    }
    return {{"domain", QString::fromStdString(result.domain)}, {"rows", rows}, {"byMail", result.byMail}};
}
}
