// SPDX-License-Identifier: MIT
#pragma once

#include "MobileController.h"
#include "MobileCalls.h"
#include "AndroidNotifications.h"
#include "backend/AccountManager.h"
#include "backend/AccountIdentity.h"
#include "backend/Backend.h"
#include "backend/types/BackendUser.h"
#include "notifications/NotificationTarget.h"
#include "plugins/PluginManager.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QTimer>
#include <QUrl>
#include <QVariant>

// Operator-configured optional transport. Java has no account credentials;
// only a live, authenticated Backend can resolve a push navigation hint.
namespace Mattermost {
class AndroidPush final : public QObject
{
public:
    AndroidPush(AccountManager& accounts, MobileController& controller, PluginManager& plugins,
                AndroidNotifications& nativeNotifications, MobileCalls* calls)
        : accounts_(accounts), controller_(controller), plugins_(plugins),
          nativeNotifications_(nativeNotifications), calls_(calls)
    {
        const JNINativeMethod methods[] = {
            {const_cast<char*>("nativeTokenChanged"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;)V"),
             reinterpret_cast<void*>(tokenChanged)},
            {const_cast<char*>("nativeCallHint"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z"),
             reinterpret_cast<void*>(callHint)}
        };
        QJniEnvironment env;
        if (!env.registerNativeMethods(javaClass, methods, 2)) {
            qWarning("Could not initialize FCM token bridge");
            return;
        }
        server_ = QUrl(QJniObject::callStaticObjectMethod(javaClass, "configuredServer",
            "(Landroid/content/Context;)Ljava/lang/String;",
            QNativeInterface::QAndroidApplication::context().object()).toString());
        if (server_.scheme() != QLatin1String("https") || server_.host().isEmpty()
            || !server_.userInfo().isEmpty() || server_.hasQuery() || server_.hasFragment()) {
            server_.clear();
            qWarning("FCM registration requires an explicit HTTPS Mattermost server");
            return;
        }
        {
            QMutexLocker lock(&mutex_);
            receiver_ = this;
        }
        connect(&accounts_, &AccountManager::accountConnected, this,
                [this](Account*, Backend*) {
            if (catalogReady_) refresh();
            queueOpen();
        });
        const auto retire = [this](Backend* backend) {
            if (registrationSession_ == backend) resetRegistration();
            if (backend && sameServer(backend->serverDomain())) {
                clearHint();
                token_.clear();
                tokenUser_.clear();
                registrationStarted_ = true;
                {
                    QMutexLocker lock(&mutex_);
                    liveRecipient_.clear();
                }
                bindRecipient({});
                QMetaObject::invokeMethod(this, [this] { refresh(); }, Qt::QueuedConnection);
            }
        };
        connect(&accounts_, &AccountManager::sessionRetirementRequested, this,
                [retire](Account*, Backend* backend) { retire(backend); });
        connect(&accounts_, &AccountManager::accountUnregistered, this, retire);
        connect(&accounts_, &AccountManager::layoutChanged, this, [this] {
            if (catalogReady_) reconcileCatalog();
        });
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
            QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V",
                                               jboolean(state == Qt::ApplicationActive));
            if (state == Qt::ApplicationActive) {
                refresh();
                queueOpen();
            }
        });
        QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V",
            jboolean(qGuiApp->applicationState() == Qt::ApplicationActive));
        hintTimeout_.setSingleShot(true);
        connect(&hintTimeout_, &QTimer::timeout, this, [this] { clearHint(); });
        if (calls_) connect(calls_, &MobileCalls::changed, this, [this] {
            if (!pendingHint_.isEmpty()) queueOpen();
        });
        queueOpen();
    }

    ~AndroidPush() override
    {
        QMutexLocker lock(&mutex_);
        if (receiver_ == this) receiver_ = nullptr;
        lock.unlock();
        clearHint();
        QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V", jboolean(false));
    }

    void catalogLoaded(bool valid)
    {
        catalogReady_ = valid;
        if (valid) reconcileCatalog();
        else {
            {
                QMutexLocker lock(&mutex_);
                liveRecipient_.clear();
            }
            bindRecipient({});
            clearHint();
        }
        queueOpen();
    }

    void queueOpen()
    {
        QMetaObject::invokeMethod(this, [this] { openHint(); }, Qt::QueuedConnection);
    }

    bool markRealtime(const NotificationTarget& target)
    {
        auto* backend = qobject_cast<Backend*>(target.accountSession.data());
        if (!eligible(backend)) return false;
        if (!target.callId.isEmpty() && calls_ && !calls_->active() && !calls_->pending()) {
            const auto existing = calls_->currentInvitation();
            if (!existing.isValid() || (existing.accountSession == target.accountSession
                    && existing.callId == target.callId)) {
                QString token;
                if (hintMatches(target, *backend))
                    token = pendingHint_.value(QStringLiteral("nonce")).toString();
                if (token.isEmpty())
                    token = QJniObject::callStaticObjectMethod(javaClass, "matchingColdToken",
                        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
                        QNativeInterface::QAndroidApplication::context().object(),
                        QJniObject::fromString(backend->getLoginUser().id).object<jstring>(),
                        QJniObject::fromString(target.channelId).object<jstring>(),
                        QJniObject::fromString(target.postId).object<jstring>(),
                        QJniObject::fromString(target.callId).object<jstring>()).toString();
                if (!token.isEmpty()) nativeNotifications_.adoptCold(token, target);
            }
        }
        return QJniObject::callStaticMethod<jboolean>(javaClass, "markRealtime",
            "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Z)Z",
            QNativeInterface::QAndroidApplication::context().object(),
            QJniObject::fromString(backend->getLoginUser().id).object<jstring>(),
            QJniObject::fromString(target.postId).object<jstring>(), jboolean(!target.callId.isEmpty()));
    }

private:
    bool sameServer(const QString& value) const
    {
        return !server_.isEmpty()
            && accountIdentityKey(value, QStringLiteral("push")) == accountIdentityKey(server_.toString(), QStringLiteral("push"));
    }

    QString uniqueRecipient() const
    {
        if (server_.isEmpty()) return {};
        const auto& layout = accounts_.layout();
        const auto* record = layout.uniqueAccountForServer(server_.toString());
        return record && layout.activeProfileAccountIds().contains(record->id)
            ? record->serverUserId : QString();
    }

    bool eligible(Backend* backend) const
    {
        const auto user = uniqueRecipient();
        return !user.isEmpty() && backend && backend->loggedIn() && !accounts_.isRetiring(backend)
            && sameServer(backend->serverDomain()) && backend->getLoginUser().id == user;
    }

    void bindRecipient(const QString& user)
    {
        QJniObject::callStaticMethod<void>(javaClass, "bindRecipient",
            "(Landroid/content/Context;Ljava/lang/String;)V",
            QNativeInterface::QAndroidApplication::context().object(),
            QJniObject::fromString(user).object<jstring>());
    }

    void reconcileCatalog()
    {
        const auto user = uniqueRecipient();
        if (!pendingHint_.isEmpty() && pendingHint_.value(QStringLiteral("user")).toString() != user)
            clearHint();
        QJniObject::callStaticMethod<void>(javaClass, "validateRecipient",
            "(Landroid/content/Context;Ljava/lang/String;)V",
            QNativeInterface::QAndroidApplication::context().object(),
            QJniObject::fromString(user).object<jstring>());
        if (!tokenUser_.isEmpty() && tokenUser_ != user) {
            token_.clear();
            tokenUser_.clear();
        }
        refresh();
    }

    bool hintMatches(const NotificationTarget& target, const Backend& backend) const
    {
        return !pendingHint_.isEmpty() && !target.callId.isEmpty()
            && pendingHint_.value(QStringLiteral("user")).toString() == backend.getLoginUser().id
            && pendingHint_.value(QStringLiteral("channel")).toString() == target.channelId
            && pendingHint_.value(QStringLiteral("post")).toString() == target.postId
            && pendingHint_.value(QStringLiteral("call_id")).toString() == target.callId
            && hintAge_.elapsed() < pendingHint_.value(QStringLiteral("remaining_ms")).toInt();
    }

    void clearHint()
    {
        hintTimeout_.stop();
        const auto nonce = pendingHint_.value(QStringLiteral("nonce")).toString();
        pendingHint_ = {};
        hintReconciled_ = false;
        if (!nonce.isEmpty())
            QJniObject::callStaticMethod<void>("io/github/ri0n/matterleast/CallsConnectionService",
                "finishCold", "(Ljava/lang/String;)V", QJniObject::fromString(nonce).object<jstring>());
    }

    void openHint()
    {
        if (server_.isEmpty() || !catalogReady_ || qGuiApp->applicationState() != Qt::ApplicationActive) return;
        const auto raw = QJniObject::callStaticObjectMethod(javaClass, "takeOpenedHint",
            "(Landroid/content/Context;)Ljava/lang/String;",
            QNativeInterface::QAndroidApplication::context().object()).toString();
        if (!raw.isEmpty()) {
            clearHint();
            pendingHint_ = QJsonDocument::fromJson(raw.toUtf8()).object();
            hintAge_.start();
        }
        if (pendingHint_.isEmpty()) return;
        const bool accept = pendingHint_.value(QStringLiteral("accept")).toBool();
        const bool verifiedCall = pendingHint_.value(QStringLiteral("call")).toBool()
            && !pendingHint_.value(QStringLiteral("call_id")).toString().isEmpty();
        const auto budget = verifiedCall ? pendingHint_.value(QStringLiteral("remaining_ms")).toInt() : 60000;
        if (hintAge_.elapsed() >= budget) {
            clearHint();
            return;
        }
        if (!hintTimeout_.isActive()) hintTimeout_.start(int(budget - hintAge_.elapsed()));
        const auto user = pendingHint_.value(QStringLiteral("user")).toString();
        if (user.isEmpty() || user != uniqueRecipient()) { clearHint(); return; }
        for (auto* backend : accounts_.registeredBackends()) {
            if (!eligible(backend) || backend->getLoginUser().id != user) continue;
            NotificationTarget target;
            target.accountSession = backend;
            target.channelId = pendingHint_.value(QStringLiteral("channel")).toString();
            target.postId = pendingHint_.value(QStringLiteral("post")).toString();
            const bool call = pendingHint_.value(QStringLiteral("call")).toBool();
            if (verifiedCall && calls_) {
                const auto invitation = calls_->currentInvitation();
                if (invitation.accountSession == backend && hintMatches(invitation, *backend)) {
                    const auto token = pendingHint_.value(QStringLiteral("nonce")).toString();
                    const bool navigate = !hintReconciled_;
                    nativeNotifications_.adoptCold(token, invitation);
                    clearHint();
                    if (accept) calls_->notificationAction(invitation, QStringLiteral("accept"));
                    else calls_->notificationAction(invitation, {});
                    if (navigate) controller_.openNotificationTarget(target);
                    return;
                }
                if (!hintReconciled_) {
                    hintReconciled_ = true;
                    plugins_.reconcileIncomingCall(plugins_.accountId(*backend), target.channelId, target.postId);
                    controller_.openNotificationTarget(target);
                }
                return; // Retain the nonce for either Open or Accept until the matching invitation.
            }
            clearHint();
            if (call) plugins_.reconcileIncomingCall(plugins_.accountId(*backend), target.channelId, target.postId);
            controller_.openNotificationTarget(target);
            return;
        }
    }

    void refresh()
    {
        if (server_.isEmpty() || !catalogReady_) return;
        QString user;
        for (auto* backend : accounts_.registeredBackends()) {
            if (eligible(backend)) {
                user = backend->getLoginUser().id;
                break;
            }
        }
        {
            QMutexLocker lock(&mutex_);
            liveRecipient_ = user;
        }
        // Do not destroy a valid persisted notification while the initial
        // keychain/session restore has not yet completed.
        if (user.isEmpty() && !registrationStarted_ && !uniqueRecipient().isEmpty()) return;
        registrationStarted_ = true;
        if (user != tokenUser_) {
            token_.clear();
            tokenUser_.clear();
        }
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread([user]() -> QVariant {
            QJniObject::callStaticMethod<void>(javaClass, "refreshToken",
                "(Landroid/content/Context;Ljava/lang/String;)V",
                QNativeInterface::QAndroidApplication::context().object(),
                QJniObject::fromString(user).object<jstring>());
            return {};
        });
    }

    static jboolean callHint(JNIEnv*, jclass, jstring userValue, jstring channelValue, jstring postValue)
    {
        const auto user = QJniObject(userValue).toString();
        const auto channel = QJniObject(channelValue).toString();
        const auto post = QJniObject(postValue).toString();
        QMutexLocker lock(&mutex_);
        if (!receiver_ || user.isEmpty() || receiver_->liveRecipient_ != user) return false;
        QMetaObject::invokeMethod(receiver_, [owner = receiver_, user, channel, post] {
            if (user != owner->uniqueRecipient()) return;
            for (auto* backend : owner->accounts_.registeredBackends()) {
                if (owner->eligible(backend) && backend->getLoginUser().id == user)
                    owner->plugins_.reconcileIncomingCall(owner->plugins_.accountId(*backend), channel, post);
            }
        }, Qt::QueuedConnection);
        return true;
    }

    static void tokenChanged(JNIEnv*, jclass, jstring userValue, jstring raw)
    {
        const auto user = QJniObject(userValue).toString();
        const auto token = QJniObject(raw).toString();
        if (token.size() > 4096) return;
        QMutexLocker lock(&mutex_);
        if (receiver_)
            QMetaObject::invokeMethod(receiver_, [owner = receiver_, user, token] {
                if (!user.isEmpty() && user != owner->uniqueRecipient()) return;
                owner->tokenUser_ = user;
                owner->token_ = token;
                if (token.isEmpty()) {
                    owner->resetRegistration();
                    owner->bindRecipient({});
                    return;
                }
                for (auto* backend : owner->accounts_.registeredBackends())
                    owner->attach(backend);
            }, Qt::QueuedConnection);
    }

    void resetRegistration()
    {
        ++registrationGeneration_;
        registrationSession_.clear();
        attachedToken_.clear();
        inflightToken_.clear();
    }

    void attach(Backend* backend)
    {
        if (!eligible(backend) || token_.isEmpty() || tokenUser_ != backend->getLoginUser().id) return;
        if (registrationSession_ != backend) {
            resetRegistration();
            registrationSession_ = backend;
        }
        if (!inflightToken_.isEmpty()) return;
        if (attachedToken_ == token_) {
            bindRecipient(backend->getLoginUser().id);
            return;
        }
        const auto token = token_;
        inflightToken_ = token;
        const auto generation = registrationGeneration_;
        const QPointer<Backend> session(backend);
        const QPointer<AndroidPush> owner(this);
        backend->attachPushDevice(QStringLiteral("android:") + token,
            [owner, session, token, generation](bool ok, const QString&) {
            if (!owner || !session || owner->registrationGeneration_ != generation
                || owner->inflightToken_ != token) return;
            owner->inflightToken_.clear();
            if (!owner->eligible(session.data())) return;
            if (ok && owner->token_ == token) {
                owner->attachedToken_ = token;
                owner->bindRecipient(session->getLoginUser().id);
                qInfo("Mattermost push device registered");
            } else if (!ok) {
                qWarning("Mattermost push device registration failed");
            }
            if (owner->token_ != token) owner->attach(session.data());
        });
    }

    AccountManager& accounts_;
    MobileController& controller_;
    PluginManager& plugins_;
    AndroidNotifications& nativeNotifications_;
    QPointer<MobileCalls> calls_;
    QUrl server_;
    QString token_, tokenUser_;
    QString liveRecipient_; // JNI reads only under mutex_; no Backend access from Java threads.
    bool catalogReady_ = false;
    bool registrationStarted_ = false;
    QJsonObject pendingHint_;
    QElapsedTimer hintAge_;
    QTimer hintTimeout_;
    bool hintReconciled_ = false;
    QPointer<Backend> registrationSession_;
    QString attachedToken_, inflightToken_;
    quint64 registrationGeneration_ = 0;
    inline static constexpr auto javaClass = "io/github/ri0n/matterleast/FcmPushService";
    inline static QMutex mutex_;
    inline static AndroidPush* receiver_ = nullptr;
};
} // namespace Mattermost
