// SPDX-License-Identifier: MIT
// Linked only into the simulator integration build.
#include "../sources/mobile/MobileController.h"
#include "channel-tree/SidebarItem.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSqlDatabase>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTimer>

static QModelIndex findChannel(QAbstractItemModel* model, const QString& id,
                               const QModelIndex& parent = {})
{
    for (int row = 0; row < model->rowCount(parent); ++row) {
        const auto index = model->index(row, 0, parent);
        if (index.data(Mattermost::SidebarItem::ChannelIdRole).toString() == id)
            return index;
        const auto child = findChannel(model, id, index);
        if (child.isValid())
            return child;
    }
    return {};
}

static bool hasBubble(QQuickItem* item, const QString& message)
{
    if (!item->isVisible())
        return false;
    if (item->property("message").toString() == message && item->width() > 0 && item->height() > 0)
        return true;
    for (auto* child : item->childItems())
        if (hasBubble(child, message))
            return true;
    return false;
}

static void startSimulatorCheck()
{
    QFile file(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
               + QStringLiteral("/fixture.json"));
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Missing local server fixture");
    const auto fixture = QJsonDocument::fromJson(file.readAll()).object();
    file.remove();
    const auto channel = fixture.value(QStringLiteral("channel")).toString();
    const auto message = fixture.value(QStringLiteral("message")).toString();
    if (channel.isEmpty() || message.isEmpty())
        qFatal("Invalid local server fixture");
    enum class Step { Login, Sidebar, Timeline, Done };
    auto* timer = new QTimer(QCoreApplication::instance());
    QObject::connect(timer, &QTimer::timeout, timer, [=, step = Step::Login]() mutable {
        for (auto* window : QGuiApplication::topLevelWindows()) {
            auto* root = qobject_cast<QQuickWindow*>(window);
            if (!root || !root->isExposed() || !root->property("catalogReady").toBool())
                continue;
            auto* controller = root->property("controller").value<Mattermost::MobileController*>();
            if (!controller)
                qFatal("Missing mobile controller");
            if (step == Step::Login) {
                auto* server = root->findChild<QQuickItem*>(QStringLiteral("loginServerField"));
                auto* user = root->findChild<QQuickItem*>(QStringLiteral("loginUserField"));
                auto* submit = root->findChild<QQuickItem*>(QStringLiteral("loginSignInButton"));
                auto* mode = root->findChild<QQuickItem*>(QStringLiteral("loginPersonalAccessTokenCheck"));
                auto* secret = root->findChild<QQuickItem*>(QStringLiteral("loginSecretField"));
                if (!server || !server->isVisible() || server->width() <= 0 || !mode || !secret || !user || !submit)
                    continue;
                auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ios-test"));
                db.setDatabaseName(QStringLiteral(":memory:"));
                if (!db.open() || !QSslSocket::supportsSsl())
                    qFatal("iOS SQL or TLS plugin unavailable");
                secret->setProperty("text", QStringLiteral("synthetic"));
                if (secret->property("text").toString() != QStringLiteral("synthetic"))
                    qFatal("Failed to populate the password field");
                mode->setProperty("checked", true);
                if (!secret->property("personalAccessToken").toBool()
                    || !secret->property("text").toString().isEmpty())
                    qFatal("Login mode switch failed");
                mode->setProperty("checked", false);
                server->setProperty("text", QStringLiteral("http://127.0.0.1:18065/"));
                user->setProperty("text", fixture.value(QStringLiteral("login")).toString());
                secret->setProperty("text", fixture.value(QStringLiteral("password")).toString());
                if (!submit->isEnabled() || !QMetaObject::invokeMethod(submit, "clicked"))
                    qFatal("Could not submit login form");
                qInfo("Submitted login to the local Mattermost server");
                step = Step::Sidebar;
                return;
            }
            if (step == Step::Sidebar) {
                if (!controller->hasAccounts() || root->property("loginVisible").toBool())
                    continue;
                const auto index = findChannel(controller->sidebar(), channel);
                if (!index.isValid())
                    continue;
                controller->activateSidebar(index);
                qInfo("Authenticated and selected the server channel");
                step = Step::Timeline;
                return;
            }
            if (step == Step::Timeline) {
                if (controller->channelId() != channel || !root->property("chatVisible").toBool()
                    || !hasBubble(root->contentItem(), message))
                    continue;
                qInfo("Found the server-generated message in the visible conversation");
                step = Step::Done;
                return;
            }
            timer->stop();
            QFile result(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                         + QStringLiteral("/integration.txt"));
            if (!result.open(QIODevice::WriteOnly) || result.write("PASS") != 4)
                qFatal("Failed to record simulator check");
            result.close();
            return;
        }
    });
    timer->start(200);
}

static void queueSimulatorCheck()
{
    // During QGuiApplication construction the iOS dispatcher cannot register timers yet.
    QMetaObject::invokeMethod(QCoreApplication::instance(), &startSimulatorCheck, Qt::QueuedConnection);
}

Q_COREAPP_STARTUP_FUNCTION(queueSimulatorCheck)
