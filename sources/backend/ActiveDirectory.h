#pragma once
#include <QObject>
#ifdef MATTERLEAST_DIRECTORY_PLUGIN
#define MATTERLEAST_HAS_DIRECTORY
#include "DirectoryPolicy.h"
#include <QCache>
#include <QJsonObject>
#include <QMap>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <atomic>
#include <memory>

namespace Mattermost {
class Backend;
class BackendUser;
class ActiveDirectory final : public QObject {
    Q_OBJECT
public:
    struct Entry {
        QString login, display, common, personal;
        DirectoryPolicy::Profile details;
        qint64 expires = 0;
        bool full = false;
    };
    ActiveDirectory(Backend& session, const QString& account, const QString& identity);
    ~ActiveDirectory() override { *canceled = true; }
    quint64 revision() const { return generation; }
    // Views subscribe across plugin activation changes. Actions require a live provider.
    static void localIdentity(QObject* context, std::function<void(QString, QString)> done);
    static ActiveDirectory* forSession(Backend* session);
    static ActiveDirectory* get(Backend* session);
    bool enabled() const { return !realm.isEmpty(); }
    bool searchEnabled() const { return allowSearch; }
    bool searchable() const { return enabled() && allowSearch; }
    int nameSource() const { return source; }
    int nameFormat() const { return format; }
    QString preview(int nameSource, int nameFormat) const;
    QString domain() const { return realm; }
    QString loginFor(const BackendUser& user) const;
    QString manualLogin(const QString& id) const { return bindings.value(id); }
    void setLogin(const BackendUser& user, const QString& login);
    bool mailEnabled() const { return allowMail; }
    QString name(const QString& login) const;
    QString displayName(const BackendUser& user, bool request);
    QJsonObject nameSnapshot() const;
    void restoreNames(const QJsonObject& snapshot);
    static QString provisionalName(const QJsonObject& snapshot, const QString& key, const QString& login);
    static QString settingsKey(const QString& account, const QString& identity);
    DirectoryPolicy::Profile profile(const BackendUser& user) const;
    void request(QString login, bool full = false, const QString& mail = {});
    void setConnected(bool enable);
    void setPreferences(int nameSource, int nameFormat, bool search, bool mail);
    void search(const QString& term, std::function<void(QStringList)> done);
signals:
    void changed();
    void checked(const QString& result);
private:
    friend class AccountTestSession;
    void syncProvider();
    void observeCredentials();
    QMetaObject::Connection credentialConnection;
    Q_SLOT void credentialsAvailable(const QString& domain, const QString& login);
    void autoConnect();
    void probe(const QString& expectedLogin);
    bool canAutoConnect() const;
    void acceptProbe(const QString& expectedLogin, const QString& domain, const Entry& entry);
    QObject* provider = nullptr;
    void flush();
    void reset();
    QString key, realm, providerId;
    QMap<QString, QString> profiles;
    QHash<QString, QString> bindings;
    bool allowMail = false;
    QStringList pending;
    QTimer timer;
    QCache<QString, Entry> cache{512};
    QCache<QString, Entry> emailProfiles{64};
    Entry self;
    int source = 0;
    int format = 0;
    bool allowSearch = false;
    bool busy = false;
    quint64 generation = 0;
    qint64 nextBatch = 0;
    std::shared_ptr<std::atomic_bool> canceled;
};
}
#endif
