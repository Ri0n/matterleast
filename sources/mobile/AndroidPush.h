// SPDX-License-Identifier: MIT
#pragma once

#include "backend/AccountManager.h"
#include "backend/Backend.h"

#include <QGuiApplication>
#include <QHash>
#include <QJniEnvironment>
#include <QJniObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <QUrl>
#include <QVariant>

// Compiled only for operator-configured Firebase builds. All HTTP operations
// remain on the authenticated Backend, never in the Android receiver.
namespace Mattermost {
class AndroidPush final : public QObject
{
public:
    explicit AndroidPush(AccountManager& accounts)
        : accounts_(accounts)
    {
        const JNINativeMethod methods[] = {
            {const_cast<char*>("nativeTokenChanged"), const_cast<char*>("(Ljava/lang/String;)V"),
             reinterpret_cast<void*>(tokenChanged)}
        };
        QJniEnvironment env;
        if (!env.registerNativeMethods(javaClass, methods, 1)) {
            qWarning("Could not initialize FCM token bridge");
            return;
        }
        server_ = QUrl(QJniObject::callStaticObjectMethod(javaClass, "configuredServer",
            "(Landroid/content/Context;)Ljava/lang/String;",
            QNativeInterface::QAndroidApplication::context().object()).toString());
        if (server_.scheme() != QLatin1String("https") || server_.host().isEmpty()
            || !server_.userInfo().isEmpty() || server_.hasQuery() || server_.hasFragment()) {
            qWarning("FCM registration requires an explicit HTTPS Mattermost server");
            return;
        }
        {
            QMutexLocker lock(&mutex_);
            receiver_ = this;
        }
        connect(&accounts_, &AccountManager::accountConnected, this,
                [this](Account*, Backend* backend) {
            if (eligible(backend)) {
                attach(backend);
                refresh();
            }
        });
        connect(&accounts_, &AccountManager::sessionRetirementRequested, this,
                [this](Account*, Backend* backend) { attached_.remove(backend); inflight_.remove(backend); });
        connect(&accounts_, &AccountManager::accountUnregistered, this,
                [this](Backend* backend) { attached_.remove(backend); inflight_.remove(backend); });
        connect(qGuiApp, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
            QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V",
                                               jboolean(state == Qt::ApplicationActive));
            if (state == Qt::ApplicationActive) refresh();
        });
        QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V",
            jboolean(qGuiApp->applicationState() == Qt::ApplicationActive));
        refresh();
    }

    ~AndroidPush() override
    {
        QMutexLocker lock(&mutex_);
        if (receiver_ == this) receiver_ = nullptr;
        QJniObject::callStaticMethod<void>(javaClass, "setForeground", "(Z)V", jboolean(false));
    }

private:
    bool eligible(Backend* backend) const
    {
        return backend && backend->loggedIn() && !accounts_.isRetiring(backend)
            && QUrl(backend->serverDomain()).adjusted(QUrl::StripTrailingSlash)
                == server_.adjusted(QUrl::StripTrailingSlash);
    }

    void refresh()
    {
        bool needed = false;
        for (auto* backend : accounts_.registeredBackends())
            needed |= eligible(backend);
        if (!needed) return;
        QNativeInterface::QAndroidApplication::runOnAndroidMainThread([]() -> QVariant {
            QJniObject::callStaticMethod<void>(javaClass, "refreshToken",
                "(Landroid/content/Context;)V",
                QNativeInterface::QAndroidApplication::context().object());
            return {};
        });
    }

    static void tokenChanged(JNIEnv*, jclass, jstring raw)
    {
        const auto token = QJniObject(raw).toString();
        if (token.isEmpty() || token.size() > 4096) return;
        QMutexLocker lock(&mutex_);
        if (receiver_)
            QMetaObject::invokeMethod(receiver_, [owner = receiver_, token] {
                owner->token_ = token;
                for (auto* backend : owner->accounts_.registeredBackends())
                    owner->attach(backend);
            }, Qt::QueuedConnection);
    }

    void attach(Backend* backend)
    {
        if (!eligible(backend) || token_.isEmpty() || attached_.value(backend) == token_
            || inflight_.contains(backend)) return;
        const auto token = token_;
        inflight_.insert(backend, token);
        const QPointer<Backend> session(backend);
        const QPointer<AndroidPush> owner(this);
        backend->attachPushDevice(QStringLiteral("android:") + token,
            [owner, session, token](bool ok, const QString&) {
            if (!owner || !session || owner->inflight_.value(session.data()) != token) return;
            owner->inflight_.remove(session.data());
            if (!owner->eligible(session.data())) return;
            if (ok) {
                owner->attached_.insert(session.data(), token);
                qInfo("Mattermost push device registered");
            } else {
                qWarning("Mattermost push device registration failed");
            }
            if (owner->token_ != token) owner->attach(session.data());
        });
    }

    AccountManager& accounts_;
    QUrl server_;
    QString token_;
    QHash<Backend*, QString> attached_, inflight_;
    inline static constexpr auto javaClass = "io/github/ri0n/matterleast/FcmPushService";
    inline static QMutex mutex_;
    inline static AndroidPush* receiver_ = nullptr;
};
} // namespace Mattermost
