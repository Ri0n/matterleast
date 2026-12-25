#include "SessionTokenStore.h"
#include "options/StorageProfile.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QHash>
#include <memory>
#include <QTimer>
#include <QUrl>

#ifdef MATTERLEAST_HAVE_KEYCHAIN
// Bundled QtKeychain exposes <qtkeychain/keychain.h>; distro development
// packages install <qt5keychain/keychain.h> or <qt6keychain/keychain.h>.
#if __has_include(<qtkeychain/keychain.h>)
#include <qtkeychain/keychain.h>
#elif QT_VERSION_MAJOR == 5
#include <qt5keychain/keychain.h>
#else
#include <qt6keychain/keychain.h>
#endif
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
    job->setInsecureFallback(false);
    QObject::connect(job, &QKeychain::Job::finished, context,
                     [callback = std::move(callback)](QKeychain::Job* finished) {
        if (!callback) return;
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
    job->start();
}

void removeKey(const QString& entryKey)
{
    auto* job = new QKeychain::DeletePasswordJob(StorageProfile::current().keychainService(),
                                                 keychainJobParent());
    job->setKey(entryKey);
    job->setInsecureFallback(false);
    job->start();
}
#endif

QString legacyKeyFor(const QString& server, const QString& username)
{
    const QUrl url(server.trimmed());
    const QString oldOrigin = url.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment
                                           | QUrl::StripTrailingSlash)
                                    .toString(QUrl::FullyEncoded)
                                    .toLower();
    QByteArray material = oldOrigin.toUtf8();
    material.append(char(0));
    material.append(username.trimmed().toUtf8());
    return StorageProfile::current().keychainKey(QStringLiteral("login-token-v1-")
        + QString::fromLatin1(
            QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex()));
}
}

void SessionTokenStore::useInMemoryBackendForTests(bool available)
{
    testStoreAvailable = available;
    testTokens = std::make_unique<QHash<QString, QString>>();
}

QString SessionTokenStore::keyFor(const QString& server,
                                  const QString& username)
{
    QUrl canonical(server.trimmed());
    canonical = canonical.adjusted(QUrl::RemoveQuery | QUrl::RemoveFragment
                                   | QUrl::StripTrailingSlash);
    // QUrl::StripTrailingSlash does not consistently remove the single root
    // slash. Our previous NetworkSessionContext always appended '/', changing
    // the SHA256 key for the same saved account. Canonicalize root explicitly.
    if (canonical.path() == QStringLiteral("/"))
        canonical.setPath(QString());
    return legacyKeyFor(canonical.toString(QUrl::FullyEncoded), username);
}

void SessionTokenStore::read(QObject* context, const QString& server,
                             const QString& username, ReadCallback callback)
{
    if (!context || server.isEmpty() || username.isEmpty()) {
        if (context) {
            QTimer::singleShot(0, context, [callback = std::move(callback)] {
                if (callback) callback(ReadStatus::NotFound, {});
            });
        }
        return;
    }
    if (testTokens) {
        const auto token = testTokens->value(keyFor(server, username));
        const auto status = !testStoreAvailable ? ReadStatus::Unavailable
            : token.isEmpty() ? ReadStatus::NotFound : ReadStatus::Found;
        QTimer::singleShot(0, context, [callback = std::move(callback), token, status] {
            if (callback) callback(status, token);
        });
        return;
    }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
    const QString canonicalKey = keyFor(server, username);
    const QString oldKey = legacyKeyFor(server, username);
    readKey(context, canonicalKey,
        [context, canonicalKey, oldKey, callback = std::move(callback)](
            ReadStatus status, const QString& token) mutable {
        if (status == ReadStatus::NotFound && oldKey != canonicalKey) {
            // Compatibility with the transient broken root-slash format
            // produced by early multi-account builds. Do not delete it here:
            // only authenticated logout removes session credentials.
            qInfo("Canonical key not found; trying pre-normalization root key");
            readKey(context, oldKey, std::move(callback));
            return;
        }
        if (callback) callback(status, token);
    });
#else
    QTimer::singleShot(0, context, [callback = std::move(callback)] {
        if (callback) callback(ReadStatus::Unavailable, {});
    });
#endif
}

void SessionTokenStore::write(QObject* context, const QString& server,
                              const QString& username, const QString& token,
                              WriteCallback callback)
{
    if (!context || server.isEmpty() || username.isEmpty() || token.isEmpty()) {
        if (context && callback) {
            QTimer::singleShot(0, context, [callback = std::move(callback)] {
                callback(false);
            });
        }
        return;
    }
    if (testTokens) {
        if (testStoreAvailable)
            testTokens->insert(keyFor(server, username), token);
        QTimer::singleShot(0, context, [callback = std::move(callback), success = testStoreAvailable] {
            if (callback) callback(success);
        });
        return;
    }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
    auto* job = new QKeychain::WritePasswordJob(StorageProfile::current().keychainService(),
                                                keychainJobParent());
    job->setKey(keyFor(server, username));
    job->setTextData(token);
    job->setInsecureFallback(false);
    QObject::connect(job, &QKeychain::Job::finished, context,
                     [callback = std::move(callback)](QKeychain::Job* finished) {
        const bool success = finished->error() == QKeychain::NoError;
        if (!success) {
            qWarning() << "Could not persist MatterLeast session to keyring:"
                       << static_cast<int>(finished->error()) << finished->errorString();
        }
        if (callback) callback(success);
    });
    job->start();
#else
    QTimer::singleShot(0, context, [callback = std::move(callback)] {
        if (callback) callback(false);
    });
#endif
}

void SessionTokenStore::remove(QObject* context, const QString& server,
                               const QString& username)
{
    if (!context || server.isEmpty() || username.isEmpty()) return;
    if (testTokens) {
        testTokens->remove(keyFor(server, username));
        return;
    }
#ifdef MATTERLEAST_HAVE_KEYCHAIN
    const QString canonicalKey = keyFor(server, username);
    removeKey(canonicalKey);
    const QString oldKey = legacyKeyFor(server, username);
    if (oldKey != canonicalKey)
        removeKey(oldKey);
#else
    Q_UNUSED(context)
    Q_UNUSED(server)
    Q_UNUSED(username)
#endif
}

} // namespace Mattermost
