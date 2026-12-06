// SPDX-License-Identifier: MIT
#include "AndroidColdCallVerifier.h"

#include "backend/HTTPConnector.h"
#include "backend/AccountIdentity.h"
#include "backend/NetworkRequest.h"
#include "backend/NetworkSessionContext.h"
#include "backend/QByteArrayCreator.h"
#include "backend/SessionTokenStore.h"
#include "plugins/IncomingCallState.h"
#include "workspaces/WorkspaceLayout.h"
#include "options/MLOptions.h"

#include <QtCore/private/qandroidextras_p.h>
#include <QJniEnvironment>
#include <QJniObject>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QMutex>
#include <QMutexLocker>
#include <functional>
#include <utility>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

namespace {
using namespace Mattermost;
constexpr auto javaClass = "io/github/ri0n/matterleast/ColdCallVerifierService";

bool validId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9]{26}$"));
    return pattern.match(id).hasMatch();
}

QUrl canonicalServer(const QString& value)
{
    QUrl url(value);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty()
        || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) return {};
    return QUrl(accountIdentityKey(value, QStringLiteral("push")).section(QChar(0x1f), 0, 0));
}

class Verifier final : public QObject
{
public:
    Verifier() : http_(&session_) {}
    void start(QString nonce, QString user, QString channel, QString post, QString expectedCall)
    {
        if (started_) return;
        started_ = true;
        nonce_ = std::move(nonce);
        QTimer::singleShot(12000, this, [this] { finish({}); });
        if (nonce_.size() != 36 || !validId(user) || !validId(channel) || !validId(post)
            || (!expectedCall.isEmpty() && !validId(expectedCall))) {
            finish({});
            return;
        }
        user_ = std::move(user);
        channel_ = std::move(channel);
        post_ = std::move(post);
        expectedCall_ = std::move(expectedCall);
        const auto server = canonicalServer(QJniObject::callStaticObjectMethod(javaClass,
            "configuredServer", "(Landroid/content/Context;)Ljava/lang/String;",
            QNativeInterface::QAndroidApplication::context().object()).toString());
        const auto layout = WorkspaceLayout::fromJson(MLOptions::instance()->value<QByteArray>(
            QStringLiteral("workspaces/layout")));
        if (server.isEmpty() || !layout) { finish({}); return; }
        const WorkspaceLayout::Account* record = nullptr;
        for (const auto& candidate : layout->accounts) {
            if (canonicalServer(candidate.serverBaseUrl) != server) continue;
            if (record) { finish({}); return; }
            record = &candidate;
        }
        if (!record || !record->hasConnectionIdentity() || record->serverUserId != user_) {
            finish({});
            return;
        }
        bool admitted = false;
        for (const auto& view : layout->views)
            if (view.id == layout->activeViewId)
                for (const auto& profile : layout->profiles)
                    if (profile.id == view.profileId)
                        admitted = profile.accountIds.contains(record->id);
        if (!admitted) { finish({}); return; }
        session_.setHost(record->serverBaseUrl);
        SessionTokenStore::read(this, record->serverBaseUrl, record->loginName,
            [this](SessionTokenStore::ReadStatus status, const QString& token) {
                if (finished_) return;
                if (status != SessionTokenStore::ReadStatus::Found || token.isEmpty()) {
                    finish({});
                    return;
                }
                session_.setToken(token);
                get(NetworkRequest(session_, QStringLiteral("users/me")), [this](const QJsonObject& data) {
                    if (data.value(QStringLiteral("id")).toString() != user_) { finish({}); return; }
                    get(NetworkRequest(session_, QStringLiteral("channels/") + channel_),
                        [this](const QJsonObject& data) {
                            const auto type = data.value(QStringLiteral("type")).toString();
                            if (data.value(QStringLiteral("id")).toString() != channel_
                                || (type != QLatin1String("D") && type != QLatin1String("G"))) {
                                finish({});
                                return;
                            }
                            get(NetworkRequest(session_, QStringLiteral("channels/") + channel_
                                    + QStringLiteral("/members/") + user_),
                                [this](const QJsonObject& member) {
                                    if (member.value(QStringLiteral("user_id")).toString() != user_
                                        || member.value(QStringLiteral("channel_id")).toString() != channel_
                                        || member.value(QStringLiteral("notify_props")).toObject()
                                               .value(QStringLiteral("mark_unread")).toString() == QLatin1String("mention")) {
                                        finish({});
                                        return;
                                    }
                                    get(NetworkRequest(session_, QString(),
                                            QStringLiteral("plugins/com.mattermost.calls/") + channel_),
                                        [this](const QJsonObject& data) {
                                            const auto call = data.value(QStringLiteral("call")).toObject();
                                            if (!verifiedIncomingCallState(call, user_, post_)) {
                                                finish({});
                                                return;
                                            }
                                            const auto id = call.value(QStringLiteral("id")).toString();
                                            if (expectedCall_.isEmpty()) finish(id);
                                            else if (id == expectedCall_) dismiss();
                                            else finish({});
                                        });
                                });
                        });
                });
            });
    }

private:
    static void restrictRequest(NetworkRequest& request)
    {
        request.setTransferTimeout(5000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::SameOriginRedirectPolicy);
    }

    void dismiss()
    {
        // Explicit local Decline only, after verifying the same server call
        // ID again. Never join or leave a conference from this service.
        NetworkRequest request(session_, QString(), dismissIncomingCallPath(channel_));
        restrictRequest(request);
        http_.post(request, QByteArrayCreator(QJsonObject{}), HttpResponseCallback(
            [this](const QJsonDocument&, const QNetworkReply& reply) {
                if (finished_) return;
                const auto status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300)
                    qWarning("Cold call decline could not be acknowledged");
                finish({});
            }));
    }

    void get(NetworkRequest request, std::function<void(const QJsonObject&)> done)
    {
        if (finished_) return;
        restrictRequest(request);
        http_.get(request, HttpResponseCallback(
            [this, done = std::move(done)](const QJsonDocument& doc, const QNetworkReply& reply) {
                if (finished_) return;
                const auto status = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (reply.error() != QNetworkReply::NoError || status < 200 || status >= 300
                    || !doc.isObject()) { finish({}); return; }
                done(doc.object());
            }));
    }

    void finish(const QString& callId)
    {
        if (finished_) return;
        finished_ = true;
        session_.clearToken();
        QJniObject::callStaticMethod<void>(javaClass, "complete",
            "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)V",
            QNativeInterface::QAndroidApplication::context().object(),
            QJniObject::fromString(nonce_).object<jstring>(), QJniObject::fromString(callId).object<jstring>());
        // Java stops the isolated service. QtServiceBase then terminates its
        // own Qt runtime; no application quit or shared state write here.
    }

    NetworkSessionContext session_;
    HTTPConnector http_;
    QString nonce_, user_, channel_, post_, expectedCall_;
    bool started_ = false;
    bool finished_ = false;
};

QMutex verifierMutex;
Verifier* verifier = nullptr;
void verify(JNIEnv*, jclass, jstring nonce, jstring user, jstring channel, jstring post, jstring expectedCall)
{
    const auto n = QJniObject(nonce).toString();
    const auto u = QJniObject(user).toString();
    const auto c = QJniObject(channel).toString();
    const auto p = QJniObject(post).toString();
    const auto id = QJniObject(expectedCall).toString();
    // Native calls arrive on the Android service thread; the verifier and
    // every network/keychain callback belong to the Qt thread.
    QMutexLocker lock(&verifierMutex);
    if (verifier)
        QMetaObject::invokeMethod(verifier, [owner = verifier, n, u, c, p, id] {
            owner->start(n, u, c, p, id);
        }, Qt::QueuedConnection);
}
} // namespace

int runAndroidColdCallVerifier(int argc, char** argv)
{
    QAndroidService app(argc, argv);
    app.setOrganizationName(QStringLiteral("matterleast"));
    app.setApplicationName(QStringLiteral("MatterLeast"));
    Verifier service;
    {
        QMutexLocker lock(&verifierMutex);
        verifier = &service;
    }
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeVerify"),
         const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V"),
         reinterpret_cast<void*>(verify)}
    };
    QJniEnvironment env;
    if (!env.registerNativeMethods(javaClass, methods, 1)) {
        qWarning("Cold call verifier JNI unavailable");
    } else {
        QJniObject::callStaticMethod<void>(javaClass, "nativeReady",
            "(Landroid/content/Context;)V",
            QNativeInterface::QAndroidApplication::context().object());
    }
    const int result = app.exec();
    {
        QMutexLocker lock(&verifierMutex);
        verifier = nullptr;
    }
    return result;
}
