// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#include <QGuiApplication>
#include <QQuickItem>
#include <QTimer>
#include <QQmlError>
#include <QNetworkInformation>
#include <QSslSocket>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickImageProvider>
#include <QPainter>
#include <QPainterPath>
#include <QThread>
#include "backend/AccountManager.h"
#include "backend/Storage.h"
#include "graphics/AvatarImage.h"
#include <QVariant>
#include <QUrl>
#include "application/ApplicationRuntime.h"
#include "MobileController.h"
#include "crypto/CryptoInitializer.h"
#include "build-config.h"

namespace {

class MobileAvatarProvider final : public QQuickImageProvider
{
public:
    explicit MobileAvatarProvider(Mattermost::AccountManager& accounts)
        : QQuickImageProvider(QQuickImageProvider::Pixmap), _accounts(accounts) {}

    QPixmap requestPixmap(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        // The QML Image explicitly requests synchronous loading. Never read
        // mutable Account/Storage objects from an image worker thread.
        if (QThread::currentThread() != _accounts.thread())
            return {};
        const auto parts = id.split(QLatin1Char('/'));
        if (parts.size() != 3)
            return {};
        const auto* account = _accounts.account(parts.at(0));
        const auto* user = account ? account->storage()->getUserById(parts.at(1)) : nullptr;
        if (!user || user->avatar.contentDigest() != parts.at(2))
            return {};
        const QPixmap original = Mattermost::avatarPixmap(user->avatar);
        if (original.isNull())
            return {};
        const int edge = qBound(24, requestedSize.isValid()
            ? qMax(requestedSize.width(), requestedSize.height()) : 96, 256);
        const auto scaled = original.scaled(edge, edge, Qt::KeepAspectRatioByExpanding,
                                            Qt::SmoothTransformation);
        QPixmap result(edge, edge);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath mask;
        mask.addEllipse(QRectF(0, 0, edge, edge));
        painter.setClipPath(mask);
        painter.drawPixmap((edge - scaled.width()) / 2, (edge - scaled.height()) / 2, scaled);
        painter.end();
        if (size)
            *size = result.size();
        return result;
    }

private:
    Mattermost::AccountManager& _accounts;
};

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    app.setOrganizationName(QStringLiteral("matterleast"));
    app.setApplicationName(QStringLiteral("MatterLeast"));
    app.setApplicationDisplayName(QStringLiteral("MatterLeast"));
    app.setApplicationVersion(QStringLiteral(PROJECT_VER));
    Mattermost::initializeCrypto();
    Mattermost::ApplicationRuntime runtime;
    runtime.initialize();
    if (QNetworkInformation::loadDefaultBackend()) {
        QObject::connect(QNetworkInformation::instance(), &QNetworkInformation::reachabilityChanged,
                         &runtime.accounts(), &Mattermost::AccountManager::onNetworkChanged);
    }
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &runtime,
        [&runtime](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive)
                runtime.accounts().onNetworkChanged();
            else if (state == Qt::ApplicationSuspended || state == Qt::ApplicationInactive)
                runtime.accounts().persistViewSessions();
        });
    if (!QSslSocket::supportsSsl())
        qWarning("No Qt TLS backend available; HTTPS sign-in will not work");
    Mattermost::MobileController controller(runtime.accounts());
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("avatars"), new MobileAvatarProvider(runtime.accounts()));
    engine.setInitialProperties({
        {QStringLiteral("controller"), QVariant::fromValue(&controller)}
    });
    bool qmlWarnings = false;
    const bool smokeTest = app.arguments().contains(QStringLiteral("--qml-smoke-test"));
    if (smokeTest) {
        QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
            [&qmlWarnings](const QList<QQmlError>& warnings) {
                if (!warnings.isEmpty())
                    qmlWarnings = true;
            });
    }
    engine.loadFromModule(QStringLiteral("MatterLeast.Mobile"), QStringLiteral("Main"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto* window = engine.rootObjects().constFirst();
    QObject::connect(&runtime.startup(), &Mattermost::ApplicationStartup::catalogLoaded, window,
        [window](bool) { window->setProperty("catalogReady", true); });
    runtime.startup().start();
    if (smokeTest) {
        // A fresh profile must open the login form without manual navigation.
        if (controller.hasAccounts() || !window->property("loginVisible").toBool())
            return 1;
        auto* loader = window->findChild<QObject*>(QStringLiteral("mobilePageLoader"));
        if (!loader || !loader->property("item").value<QObject*>())
            return 1;
        auto* server = window->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
        auto* user = window->findChild<QQuickItem*>(QStringLiteral("loginUserField"));
        if (!server || !user)
            return 1;
        // Keep the login page alive across rendered frames; vary the text
        // and viewport height as when an Android keyboard opens/closes.
        QTimer loginEdits;
        int step = 0;
        QObject::connect(&loginEdits, &QTimer::timeout, &app, [&] {
            if (step < 12) {
                auto* field = step < 6 ? server : user;
                field->forceActiveFocus();
                field->setProperty("text", QString(step * 8 + 1, QLatin1Char('a')));
                window->setProperty("height", step % 2 ? 420 : 800);
                ++step;
                return;
            }
            loginEdits.stop();
            window->setProperty("showLogin", false);
            window->setProperty("showPreview", true);
            if (!loader->property("item").value<QObject*>()) {
                app.exit(1);
                return;
            }
            QTimer::singleShot(250, &app, [&app, &qmlWarnings] { app.exit(qmlWarnings ? 1 : 0); });
        });
        loginEdits.start(50);
        return app.exec();
    }
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &runtime, [&runtime] {
        runtime.accounts().persistViewSessions();
    });
    return app.exec();
}
