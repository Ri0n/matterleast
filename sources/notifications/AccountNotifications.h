#pragma once

#include <functional>
#include <QHash>
#include <QObject>
#include <QPointer>
#include "NotificationTarget.h"

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendPost;
class PluginManager;
struct IncomingCall;

// Observe account notifications independently of any window or active View.
// Frontends supply exact-destination visibility and consume semantic delivery
// requests; no window, native notification or audio object is needed here.
class AccountNotifications final : public QObject
{
    Q_OBJECT
public:
    static constexpr int RingingDurationMs = 30000;
    using Visibility = std::function<bool(Backend&, const QString&, const QString&)>;
    explicit AccountNotifications(PluginManager& plugins,
                                  Visibility visible = {}, QObject* parent = nullptr);
    ~AccountNotifications() override;

    // Optional shared Markdown recognition supplied by GUI frontends. The
    // server's mention metadata still decides notification admission.
    using PersonalMentionDetector = std::function<bool(const QString&, const QString&)>;
    void setPersonalMentionDetector(PersonalMentionDetector detector);
    // Enable desktop delivery options and supply account-qualified semantic
    // tab state. Android keeps legacy eligibility until its sound delivery
    // can honor these options; standalone thread tabs need not be pinned.
    using OpenThreadTabDetector = std::function<bool(const Account&, const QString&, const QString&)>;
    void enableDesktopMessageDelivery(OpenThreadTabDetector detector);
    void watch(Account& owner);
    void unwatch(const Backend* source);
    void answerIncomingCall(const NotificationTarget& target, bool accept);

signals:
    void notificationRequested(const QString& title, const QString& body,
                               const NotificationTarget& target, bool taskbarAttention);
    void sessionCleared(QObject& session);
    void callClosed(QObject& session, const QString& callId);
    void missedCallRequested(const QString& title, const QString& body, const NotificationTarget& target);
    void ringingChanged(bool ringing);
    void localSoundRequested(SoundEvent event);
    void invitationRingingStopped(QObject& source, const QString& callId);

private:
    void notify(Account& owner, Backend& source, BackendChannel& channel, const BackendPost& post);
    Backend* sourceForAccount(const QString& accountId) const;
    void incomingCall(const IncomingCall& call, bool missed = false);
    void stopRinging(Backend* source, const QString& callId, quint64 generation = 0);
    PluginManager& plugins_;
    Visibility visible_;
    PersonalMentionDetector personalMention_;
    OpenThreadTabDetector openThreadTab_;
    struct Subscription {
        QPointer<Account> owner;
        QPointer<Backend> source;
        QObject* context = nullptr;
    };
    QHash<const Backend*, Subscription> subscriptions_;
    struct RingingInvitation { quint64 generation; bool audible; };
    QHash<const Backend*, QHash<QString, RingingInvitation>> ringing_;
    bool hasAudibleRinging() const;
    quint64 callGeneration_ = 0;
};

} // namespace Mattermost
