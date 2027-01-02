#pragma once

#include <functional>

#include <QObject>
#include "workspaces/WorkspaceLayout.h"

namespace Mattermost {

/** Asynchronous platform keyring storage; never falls back to plaintext. */
class SessionTokenStore
{
public:
    enum class ReadStatus { Found, NotFound, Unavailable };

    using ReadCallback = std::function<void(ReadStatus, const QString&)>;
    using WriteCallback = std::function<void(bool)>;

    // Ordered lookup. Writes always target the first key. Only a missing
    // entry permits another lookup, never a locked or unavailable keyring.
    static QStringList keysFor(const WorkspaceLayout::Account& account);
    static QStringList legacyKeys(const QString& server, const QString& login);
    static void read(QObject* context, QStringList keys, ReadCallback callback);
    static void write(QObject* context, const QString& key, const QString& token,
                      WriteCallback callback = {});
    static void remove(const QStringList& keys);

    // Explicit process-local test backend; never selected by application settings.
    // @test-support Exercise credential-store availability without touching the system keyring.
    static void useInMemoryBackendForTests(bool available = true);
};

} // namespace Mattermost
