// SPDX-License-Identifier: MIT
#pragma once
#include <QObject>
#include <QHash>
#include <QSet>
#include <QQueue>
#include <QTimer>
#include <QElapsedTimer>
#include <QStringList>

class QJsonObject;

namespace Mattermost {
class Backend;
class BackendPost;

// Session-local protocol projection. No post ownership, disk cache or UI.
class ReadReceiptService final : public QObject
{
    Q_OBJECT
public:
    explicit ReadReceiptService(Backend& backend);
    static bool eligible(const BackendPost& post);
    int status(const BackendPost& post) const;
    QStringList readers(const BackendPost& post) const;
    void refreshDirect(const QString& channelId);
    void notifyDirect(const QString& channelId);
    void watchOwn(const BackendPost& post);
    void observeRead(const BackendPost& post);
signals:
    void changed(const QString& channelId);
private:
    enum class Availability { Unknown, Available, Missing };
    struct DirectState {
        qint64 viewed = -1;
        qint64 requestedAt = -10000;
        quint64 revision = 0;
        bool fetching = false;
        bool supported = false;
        bool notifyPending = false;
    };
    QString directPeer(const QString& channelId) const;
    bool knownMember(const QString& channelId) const;
    bool usable() const;
    void clear();
    void flushMentions();
    void sendDirect(const QString& channelId);
    void handleCustomEvent(const QString& name, const QJsonObject& data, const QJsonObject& broadcast);
    Backend& backend_;
    QElapsedTimer clock_;
    QTimer batchTimer_;
    quint64 generation_ = 0;
    Availability dm_ = Availability::Unknown;
    Availability mentions_ = Availability::Unknown;
    QHash<QString, DirectState> direct_;
    // Bound the optional protocol cache independently of history residency.
    QHash<QString, QString> ownChannels_;
    QHash<QString, QStringList> readers_;
    QSet<QString> fetch_, fetched_, mark_, marked_;
    QQueue<QString> markedOrder_;
    QSet<QString> inFlightFetch_;
    bool fetchBusy_ = false;
    bool markBusy_ = false;
};
}
