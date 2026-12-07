// SPDX-License-Identifier: MIT
#pragma once

#include <QObject>
#include <QPointer>
#include <QJsonObject>
#include <QSet>
#include <QVector>
#include <QString>

namespace Mattermost {
class Account;

// Shared, demand-driven collection pagination. Presentation owns rows, not
// REST pagination, result buffering or request generations.
class PostCollectionPager final : public QObject
{
    Q_OBJECT
public:
    enum class Kind { Saved, RecentMentions, Search };
    explicit PostCollectionPager(Account& account);
    void reset();
    void sessionChanged(bool online);
    void loadNext(Kind kind, const QString& teamId = {}, const QString& terms = {});
    bool loading() const { return _loading; }
    bool retryPending() const { return _retry; }
    bool hasMore() const;
    bool canRequest() const;
    bool online() const { return _online; }
    static constexpr int PageSize = 10;

signals:
    void pageReady(const QVector<QJsonObject>& posts);
    void changed();
    void failed();

private:
    void appendPage(const QVector<QJsonObject>& raw);
    void appendBuffered();
    QPointer<Account> _account;
    QSet<QString> _seen;
    QVector<QJsonObject> _buffer;
    int _bufferOffset = 0;
    int _nextPage = 0;
    quint64 _generation = 0;
    bool _online = false;
    bool _loading = false;
    bool _serverHasMore = false;
    bool _retry = false;
};
}
