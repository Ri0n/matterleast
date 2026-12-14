// SPDX-License-Identifier: MIT
#pragma once

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QPointer>
#include <QSet>

#include "calls/CallsSession.h"
#include "notifications/NotificationTarget.h"

namespace Mattermost {
class PluginManager;
class AccountNotifications;

// Presentation of the single application Calls session. No network or
// media ownership; participant rows use session IDs, not user IDs.
class MobileCalls final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(bool incoming READ incoming NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool finished READ finished NOTIFY changed)
    Q_PROPERTY(bool declined READ declined NOTIFY changed)
    Q_PROPERTY(bool retrying READ retrying NOTIFY changed)
    Q_PROPERTY(bool muted READ muted NOTIFY changed)
    Q_PROPERTY(bool cameraAvailable READ cameraAvailable NOTIFY changed)
    Q_PROPERTY(bool cameraEnabled READ cameraEnabled NOTIFY changed)
    Q_PROPERTY(bool cameraBusy READ cameraBusy NOTIFY changed)
    Q_PROPERTY(bool screenAvailable READ screenAvailable NOTIFY changed)
    Q_PROPERTY(bool screenPending READ screenPending NOTIFY changed)
    Q_PROPERTY(bool screenActive READ screenActive NOTIFY changed)
    Q_PROPERTY(QString accountId READ accountId NOTIFY changed)
    Q_PROPERTY(QString channelId READ channelId NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString featuredSessionId READ featuredSessionId NOTIFY presentationChanged)
public:
    MobileCalls(PluginManager& manager, CallsSession& session);
    ~MobileCalls() override;
    void bindNotifications(AccountNotifications& notifications);
    void notificationAction(const NotificationTarget& target, const QString& action);
    bool incoming() const { return incoming_.isValid(); }
    NotificationTarget currentInvitation() const { return incoming_; }
    Q_INVOKABLE void answerIncoming(bool accept);
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return rows_.size(); }
    QString featuredSessionId() const { return featuredSessionId_; }
    bool active() const;
    bool pending() const { return pending_; }
    bool connected() const;
    bool finished() const;
    bool declined() const;
    bool retrying() const;
    Q_INVOKABLE void callAgain();
    bool muted() const { return snapshot_.microphoneMuted; }
    bool cameraAvailable() const { return cameraAvailable_; }
    bool cameraEnabled() const { return cameraEnabled_; }
    bool cameraBusy() const { return cameraBusy_; }
    bool screenAvailable() const { return session_ && session_->screenSharingAvailable(); }
    bool screenPending() const { return session_ && session_->screenSharingPending(); }
    bool screenActive() const { return session_ && session_->screenSharingActive(); }
    QString accountId() const { return snapshot_.accountId; }
    QString channelId() const { return snapshot_.channelId; }
    QString title() const { return incoming() ? incomingCaller_ : title_; }
    QString status() const;
    QString error() const;
    Q_INVOKABLE void join(const QString& account, const QString& channel, const QString& title);
    Q_INVOKABLE QString cardAction(const QString& account, const QString& channel,
                                   const QString& post, bool ended) const;
    Q_INVOKABLE void activateCard(const QString& account, const QString& channel,
                                  const QString& title, const QString& post, const QString& action);
    Q_INVOKABLE void leave();
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void toggleCamera();
    Q_INVOKABLE void toggleScreen();
    Q_INVOKABLE void switchCamera();
    Q_INVOKABLE void setPresentationVisible(bool visible);
    Q_INVOKABLE void showAudioRoutes();
    Q_INVOKABLE int elapsedSeconds() const;

signals:
    void changed();
    void countChanged();
    void presentationChanged();
    void showRequested();
    void backgroundInvitation(const QString& title, const QString& caller,
                              const NotificationTarget& target, int remainingMs);

private:
    void refresh();
    bool presentsIncoming(const NotificationTarget& target) const;
    void publishBackgroundInvitation();
    void clearIncoming();
    void updateRingtone();
    void requestJoin(const QString& account, const QString& channel, const QString& title,
                     const QString& post = {}, const QString& action = {});
    void beginJoin(const QString& account, const QString& channel,
                   const QString& post, const QString& action);
    void setVideoFrame(const QString& sessionId, const QImage& frame);
    void setScreenFrame(const QString& sessionId, const QImage& frame);
    void updatePresentation();
    enum Role { UserId = Qt::UserRole + 1, DisplayName, Muted, Speaking, VideoFrame,
                SessionId, LocalParticipant, ScreenSharing, TileIndex };
    PluginManager& manager_;
    QPointer<CallsSession> session_;
    QPointer<AccountNotifications> notifications_;
    NotificationTarget incoming_;
    QString incomingCaller_;
    qint64 ringDeadlineMs_ = 0;
    bool ringing_ = false;
    bool answering_ = false;
    MatterLeast::PluginApi::CallsSnapshot snapshot_;
    QList<MatterLeast::PluginApi::CallsParticipant> rows_;
    QHash<QString, QImage> videoFrames_;
    QHash<QString, QImage> screenFrames_;
    QSet<QString> cameraSessions_;
    QSet<QString> screenSessions_;
    QHash<QString, int> tileIndices_;
    QString featuredSessionId_;
    QString title_;
    QString localError_;
    QString requestedAccount_;
    QString requestedChannel_;
    QElapsedTimer elapsed_;
    quint64 requestGeneration_ = 0;
    bool pending_ = false;
    bool cameraAvailable_ = false;
    bool cameraEnabled_ = false;
    bool cameraBusy_ = false;
};
} // namespace Mattermost
