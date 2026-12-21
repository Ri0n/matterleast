// SPDX-License-Identifier: MIT
#pragma once
#include "chat-area/ProjectedUserStatusWatch.h"
#include <QAbstractListModel>
#include <QPointer>
#include <QPair>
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
    Q_PROPERTY(int pendingDraftRemovalCount READ pendingDraftRemovalCount NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(bool canLoad READ canLoad NOTIFY changed)
    Q_PROPERTY(bool online READ online NOTIFY changed)
    Q_PROPERTY(bool scheduledAvailable READ scheduledAvailable NOTIFY changed)
    Q_PROPERTY(bool scheduledOpen READ scheduledOpen NOTIFY scheduledChanged)
    Q_PROPERTY(bool scheduledScoped READ scheduledScoped NOTIFY scheduledChanged)
    Q_PROPERTY(QVariantList scheduledRows READ scheduledRows NOTIFY scheduledChanged)
    Q_PROPERTY(bool scheduledBusy READ scheduledBusy NOTIFY scheduledChanged)
    Q_PROPERTY(QString scheduledError READ scheduledError NOTIFY scheduledChanged)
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
    bool scheduledAvailable() const;
    bool scheduledOpen() const { return _scheduledOpen; }
    bool scheduledScoped() const { return !_scheduledChannel.isEmpty(); }
    QVariantMap scheduledEntry(const QString& id) const;
    void openScheduledFor(const QString& channel, const QString& root);
    QVariantList scheduledRows() const { return _scheduledRows; }
    bool scheduledBusy() const { return _scheduledBusy; }
    QString scheduledError() const { return _scheduledError; }
    Q_INVOKABLE void openScheduled();
    Q_INVOKABLE void closeScheduled();
    Q_INVOKABLE void reloadScheduled();
    Q_INVOKABLE bool rescheduleScheduled(const QString& id, const QString& choice);
    Q_INVOKABLE bool cancelScheduled(const QString& id);
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariantMap entry(const QString& key) const;
    void open(Account& account, Mode mode, const QString& terms = {}, const QString& teamId = {});
    void openPinned(Account& account, BackendChannel& channel);
    QString pinnedChannelId() const { return _pinnedChannelId; }
    Q_PROPERTY(QString searchTerms READ searchTerms NOTIFY changed)
    QString searchTerms() const { return _terms; }
    Q_PROPERTY(QString searchTeamId READ searchTeamId NOTIFY changed)
    QString searchTeamId() const { return _searchTeamId; }
    Q_PROPERTY(QVariantList searchScopes READ searchScopes NOTIFY searchScopesChanged)
    QVariantList searchScopes() const;
    Q_PROPERTY(QVariantList savedSearches READ savedSearches NOTIFY savedSearchesChanged)
    QVariantList savedSearches() const;
    Q_INVOKABLE bool saveSearchFavorite(const QString& teamId, const QString& terms, const QString& name);
    Q_INVOKABLE bool removeSearchFavorite(const QString& id);
    bool removePinned(const QString& key);
    void clear();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void search(const QString& terms, const QString& teamId = {});
    Q_INVOKABLE void loadMore();
    bool removeSaved(const QString& key);
    int pendingDraftRemovalCount() const { return int(_pendingDraftRemovals.size()); }
    Q_INVOKABLE bool stageDraftRemoval(const QString& accountId, const QString& key);
    Q_INVOKABLE void undoDraftRemoval();
    Q_INVOKABLE void cancelDraftRemovals();
    Q_INVOKABLE void commitDraftRemovals();
private:
    void bindSession(Backend* session);
    void finishScheduledMutation(bool success, const QString& error);
    void appendPosts(const QVector<QJsonObject>& raw);
    void refreshDrafts();
    void refreshPinnedRows();
    QVariantMap postRow(const BackendPost& post) const;
    void replaceRows(const QVector<QVariantMap>& rows);
    void refreshAuthorStatuses();
    QString origin(const QString& channel, const QString& root) const;
    enum { RowRole = Qt::UserRole + 1 };
    Mode _mode = None;
    QPointer<Account> _account;
    QPointer<Backend> _session;
    std::unique_ptr<PostCollectionPager> _pager;
    std::unique_ptr<QObject> _connections;
    QMetaObject::Connection _flagConnection;
    QMetaObject::Connection _scheduledConnection, _scheduledAvailability;
    QVariantList _scheduledRows;
    QString _scheduledChannel, _scheduledRoot;
    QString _scheduledError;
    quint64 _scheduledGeneration = 0;
    bool _scheduledOpen = false, _scheduledBusy = false, _scheduledDirty = false;
    QVector<QVariantMap> _rows;
    ProjectedUserStatusWatch _statusWatch;
    // View-only ordered stack of keys and revisions, never persisted.
    QVector<QPair<QString, qint64>> _pendingDraftRemovals;
    QString _terms;
    QString _searchTeamId;
    bool _failed = false;
    QPointer<BackendChannel> _pinnedChannel;
    QString _pinnedChannelId;
    quint64 _pinnedGeneration = 0;
    bool _pinnedLoading = false;
signals:
    void changed();
    void scheduledChanged();
    void searchScopesChanged();
    void savedSearchesChanged();
    void scheduledMutationFinished(bool success);
};
}
