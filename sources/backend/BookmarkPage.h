// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QUrl>
#include <QTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QVariantMap>

namespace Mattermost {
class ChannelBookmarks;

// One page editor per conversation, scoped to the lifetime of its bookmark list.
class BookmarkPage final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString title READ title NOTIFY contentChanged)
    Q_PROPERTY(QString text READ text NOTIFY contentChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY stateChanged)
    Q_PROPERTY(bool creating READ creating NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY stateChanged)
    Q_PROPERTY(QStringList history READ history NOTIFY stateChanged)
public:
    explicit BookmarkPage(ChannelBookmarks& owner);
    ~BookmarkPage() override;
    QString title() const { return title_; }
    QString text() const { return text_; }
    QString notice() const {
        return active_ && scope_.isEmpty() && dirty() && notice_.isEmpty()
            ? tr("Draft kept in memory only.") : notice_;
    }
    bool creating() const { return id_.isEmpty(); }
    bool busy() const { return busy_; }
    bool dirty() const { return text_ != base_ || (creating() && !title_.isEmpty()); }
    QStringList history() const;
    Q_INVOKABLE void create();
    Q_INVOKABLE void edit(const QString& title, const QString& text);
    Q_INVOKABLE void save();
    Q_INVOKABLE void restore(int index);
    Q_INVOKABLE void discard();
    Q_INVOKABLE void exportTo(const QUrl& destination);
    Q_INVOKABLE void close();
    void open(const QVariantMap& row);
    static QString merge(const QString& base, const QString& local, const QString& remote);
signals:
    void opened();
    void closed();
    void contentChanged();
    void stateChanged();
private:
    friend class ChannelBookmarks;
    void load(const QVariantMap& row, bool reconcile);
    void check(const QString& uploaded = {});
    void upload();
    void finish(const QJsonObject& response);
    void fail(const QString& reason);
    void start(const QVariantMap& row);
    void readDraft(const QVariantMap& row);
    QByteArray key_;
    QMap<QString, QJsonObject> memory_;
    bool persist();
    void persistAfterMove(const QString& old);
    void remember(const QString& text);
    QString path(const QString& id) const;
    QVariantMap current(const QVariantList& rows) const;
    ChannelBookmarks& owner_;
    QTimer autosave_;
    quint64 serial_ = 0;
    bool active_ = false, busy_ = false;
    QString scope_, id_, file_, title_, base_, text_, notice_;
    QJsonArray history_;
};
}
