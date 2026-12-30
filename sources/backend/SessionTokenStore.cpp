#include "SessionTokenStore.h"
#include "AccountIdentity.h"
#include "options/StorageProfile.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QHash>
#include <memory>
#include <QTimer>
#include <utility>

#ifdef MATTERLEAST_HAVE_KEYCHAIN
#include "KeychainJob.h"
#endif

namespace Mattermost {
namespace {
std::unique_ptr<QHash<QString, QString>> testTokens;
bool testStoreAvailable = true;
#ifdef MATTERLEAST_HAVE_KEYCHAIN
// libsecret/QtKeychain can still deliver the completion after the requesting
// Account has been destroyed. A job must not be owned by that short-lived
// context: QtKeychain holds it until finished() and auto-deletes the job.
// The QObject connection's *receiver* remains the original context, so no
// callbacks are invoked for a destroyed account.
QObject* keychainJobParent()
{
    return QCoreApplication::instance();
}

void readKey(QObject* context, const QString& entryKey,
             SessionTokenStore::ReadCallback callback)
{
    auto* job = new QKeychain::ReadPasswordJob(StorageProfile::current().keychainService(),
                                               keychainJobParent());
    job->setKey(entryKey);
    KeychainJob::start(job, context,
                     [callback = std::move(callback)](QKeychain::Job* finished) {
        if (!callback) return;
        if (!finished) {
            callback(SessionTokenStore::ReadStatus::Unavailable, {});
            return;
        }
        const auto* readJob = static_cast<QKeychain::ReadPasswordJob*>(finished);
        if (finished->error() == QKeychain::NoError) {
            const QString token = readJob->textData();
            callback(token.isEmpty() ? SessionTokenStore::ReadStatus::NotFound
                                     : SessionTokenStore::ReadStatus::Found, token);
        } else if (finished->error() == QKeychain::EntryNotFound) {
            callback(SessionTokenStore::ReadStatus::NotFound, {});
        } else {
            qWarning() << "Unable to read saved MatterLeast session from keyring:"
                       << static_cast<int>(finished->error()) << finished->errorString();
            callback(SessionTokenStore::ReadStatus::Unavailable, {});
        }
    });
}

void removeKey(const QString& entryKey)
{
    auto* job = new QKeychain::DeletePasswordJob(StorageProfile::current().keychainService(),
                                                 keychainJobParent());
    job->setKey(entryKey);
    KeychainJob::start(job, job);
}
#endif

QString entryKey(const QString& prefix, const QByteArray& material)
{
    return StorageProfile::current().keychainKey(prefix + QString::fromLatin1(
        QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex()));
}
}

void SessionTokenStore::useInMemoryBackendForTests(bool available)
{
    testStoreAvailable = available;
    testTokens = std::make_unique<QHash<QString, QString>>();
}

QStringList SessionTokenStore::legacyKeys(const QString& server, const QString& login)
{
    if (server.isEmpty() || login.isEmpty()) return {};
    const auto prefix = QStringLiteral("login-token-v1-");
    const auto canonical = legacyLoginIdentity(server, login);
    const auto old = legacyLoginIdentity(server, login, false);
    QStringList keys{entryKey(prefix, canonical)};
    if (old != canonical) keys.append(entryKey(prefix, old));
    return keys;
}

QStringList SessionTokenStore::keysFor(const WorkspaceLayout::Account& account)
{
    const auto identity = accountIdentityKey(account.serverBaseUrl, account.serverUserId);
    if (account.id.isEmpty() || identity.isEmpty() || account.loginName.isEmpty()) return {};
    // Even a late write after removal cannot authorize a different endpoint or user.
    QStringList keys{entryKey(QStringLiteral("login-token-v2-"),
        account.id.toUtf8() + char(0) + identity.toUtf8() + char(0) + account.loginName.toUtf8()
        + char(0) + QByteArray::number(qMax(1u, account.tokenGeneration)))};
    if (!account.tokenGeneration)
        keys.append(legacyKeys(account.serverBaseUrl, account.loginName));
    return keys;
}

void SessionTokenStore::read(QObject* context, QStringList keys, ReadCallback callback)
{
    if (!context || !callback) return;
    if (keys.isEmpty()) {
        QTimer::singleShot(0, context, [callback = std::move(callback)] {
            callback(ReadStatus::NotFound, {});
        });
        return;
    }
    const auto key = keys.takeFirst();
    auto complete = [context, keys = std::move(keys), callback = std::move(callback)](
                        ReadStatus status, const QString& token) mutable {
        if (status == ReadStatus::NotFound && !keys.isEmpty())
            read(context, std::move(keys), std::move(callback));
        else
            callback(status, token);
    };
    if (testTokens) {
        const auto token = testStoreAvailable ? testTokens->value(key) : QString();
        const auto status = !testStoreAvailable ? ReadStatus::Unavailable
            : token.isEmpty() ? ReadStatus::NotFound : ReadStatus::Found;
        QTimer::singleShot(0, context, [complete = std::move(complete), token, status]() mutable {
            complete(status, token);
        });
        return;
    }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
    readKey(context, key, std::move(complete));
#else
    QTimer::singleShot(0, context, [complete = std::move(complete)]() mutable {
        complete(ReadStatus::Unavailable, {});
    });
#endif
}

void SessionTokenStore::write(QObject* context, const QString& key,
                              const QString& token, WriteCallback callback)
{
    if (!context || key.isEmpty() || token.isEmpty()) {
        if (context && callback) {
            QTimer::singleShot(0, context, [callback = std::move(callback)] {
                callback(false);
            });
        }
        return;
    }
    if (testTokens) {
        if (testStoreAvailable)
            testTokens->insert(key, token);
        QTimer::singleShot(0, context, [callback = std::move(callback), success = testStoreAvailable] {
            if (callback) callback(success);
        });
        return;
    }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
    auto* job = new QKeychain::WritePasswordJob(StorageProfile::current().keychainService(),
                                                keychainJobParent());
    job->setKey(key);
    job->setTextData(token);
    KeychainJob::start(job, context,
                     [callback = std::move(callback)](QKeychain::Job* finished) {
        const bool success = finished && finished->error() == QKeychain::NoError;
        if (finished && !success) {
            qWarning() << "Could not persist MatterLeast session to keyring:"
                       << static_cast<int>(finished->error()) << finished->errorString();
        }
        if (callback) callback(success);
    });
#else
    QTimer::singleShot(0, context, [callback = std::move(callback)] {
        if (callback) callback(false);
    });
#endif
}

void SessionTokenStore::remove(const QStringList& keys)
{
    for (const auto& key : keys) {
        if (testTokens) {
            if (testStoreAvailable) testTokens->remove(key);
            continue;
        }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
        removeKey(key);
#endif
    }
}

} // namespace Mattermost
