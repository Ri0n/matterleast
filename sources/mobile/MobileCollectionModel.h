// SPDX-License-Identifier: MIT
#pragma once
#include <QAbstractListModel>
#include <QPointer>
#include <QVariantMap>
#include <QVector>
#include <memory>

namespace Mattermost {
class Account;
class Backend;
class BackendChannel;
class BackendPost;
class PostCollectionPager;

// Dense, virtualized collection rows. They never become a channel timeline
// or participate in automatic read acknowledgement.
class MobileCollectionModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int mode READ mode NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool canLoad READ canLoad NOTIFY changed)
    Q_PROPERTY(bool online READ online NOTIFY changed)
public:
    enum Mode { None, Saved, Drafts, RecentMentions, Search, Pinned };
    Q_ENUM(Mode)
    explicit MobileCollectionModel(QObject* parent = nullptr);
    ~MobileCollectionModel() override;
    int mode() const { return _mode; }
    QString title() const;
    static QString titleForMode(Mode mode);
    QString status() const;
    bool loading() const;
    bool failed() const { return _failed; }
    bool canLoad() const;
    bool online() const;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariantMap entry(const QString& key) const;
    void open(Account& account, Mode mode, const QString& terms = {});
    void openPinned(Account& account, BackendChannel& channel);
    QString pinnedChannelId() const { return _pinnedChannelId; }
    Q_PROPERTY(QString searchTerms READ searchTerms NOTIFY changed)
    QString searchTerms() const { return _terms; }
    bool removePinned(const QString& key);
    void clear();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void search(const QString& terms);
    Q_INVOKABLE void loadMore();
    bool removeSaved(const QString& key);
private:
    void bindSession(Backend* session);
    void appendPosts(const QVector<QJsonObject>& raw);
    void refreshDrafts();
    void refreshPinnedRows();
    QVariantMap postRow(const BackendPost& post) const;
    void replaceRows(const QVector<QVariantMap>& rows);
    QString origin(const QString& channel, const QString& root) const;
    enum { RowRole = Qt::UserRole + 1 };
    Mode _mode = None;
    QPointer<Account> _account;
    QPointer<Backend> _session;
    std::unique_ptr<PostCollectionPager> _pager;
    std::unique_ptr<QObject> _connections;
    QMetaObject::Connection _flagConnection;
    QVector<QVariantMap> _rows;
    QString _terms;
    bool _failed = false;
    QPointer<BackendChannel> _pinnedChannel;
    QString _pinnedChannelId;
    quint64 _pinnedGeneration = 0;
    bool _pinnedLoading = false;
signals:
    void changed();
};
}
