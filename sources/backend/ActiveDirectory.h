#pragma once
#include <QObject>
#ifdef Q_OS_WIN
#include <QCache>
#include <QTimer>
#include <functional>
#include <atomic>
#include <memory>

namespace Mattermost {
class Backend;
class ActiveDirectory final : public QObject {
    Q_OBJECT
public:
    struct Entry {
        QString login, display, common, personal;
        QStringList details;
        qint64 expires = 0;
        bool full = false;
    };
    ActiveDirectory(Backend& session, const QString& account, const QString& identity);
    ~ActiveDirectory() override { *canceled = true; }
    quint64 revision() const { return generation; }
    static ActiveDirectory* get(Backend* session);
    bool enabled() const { return !realm.isEmpty(); }
    bool searchable() const { return enabled() && allowSearch; }
    int nameSource() const { return source; }
    QString domain() const { return realm; }
    QString name(const QString& login) const;
    QStringList profile(const QString& login) const;
    void request(QString login, bool full = false);
    void configure(bool enable, bool search, int nameSource);
    void search(const QString& term, std::function<void(QStringList)> done);
signals:
    void changed();
    void checked(const QString& result);
private:
    void flush();
    void reset();
    QString key, realm, pendingProfile;
    QStringList pending;
    QTimer timer;
    QCache<QString, Entry> cache{512};
    int source = 0;
    bool allowSearch = false;
    bool busy = false;
    quint64 generation = 0;
    qint64 nextBatch = 0;
    std::shared_ptr<std::atomic_bool> canceled;
};
}
#endif
