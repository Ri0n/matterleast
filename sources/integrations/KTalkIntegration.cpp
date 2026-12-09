/**
 * @file KTalkIntegration.cpp
 * @brief Native adapter for a server-provided KTalk Mattermost plugin.
 *
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of Mattermost-QT.
 */

#include "KTalkIntegration.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QStyle>
#include <QWidget>

#include "backend/Backend.h"

namespace Mattermost {
namespace {

QIcon defaultVideoIcon()
{
    QIcon icon = QIcon::fromTheme(QStringLiteral("camera-video"));
    if (icon.isNull() && QApplication::style()) {
        icon = QApplication::style()->standardIcon(QStyle::SP_MediaPlay);
    }
    return icon;
}

} // namespace

KTalkIntegration& KTalkIntegration::instance(Backend& backend)
{
    auto* integration = backend.findChild<KTalkIntegration*>(
        QString(), Qt::FindDirectChildrenOnly);
    if (!integration) {
        integration = new KTalkIntegration(backend);
    }
    return *integration;
}

KTalkIntegration::KTalkIntegration(Backend& backend)
    : QObject(&backend)
    , service_(KTalkService::instance(backend))
    , icon_(defaultVideoIcon())
{
    connect(&service_, &KTalkService::availabilityChanged, this, [this](bool available) {
        emit availabilityChanged(available);
        if (available)
            service_.requestIcon();
    });
    connect(&service_, &KTalkService::iconChanged, this, &KTalkIntegration::refreshIcon);
    refreshIcon();
    service_.requestIcon();
}

void KTalkIntegration::refreshIcon()
{
    QPixmap pixmap;
    icon_ = pixmap.loadFromData(service_.iconData()) ? QIcon(pixmap) : defaultVideoIcon();
    emit iconChanged();
    service_.requestIcon();
}

void KTalkIntegration::startMeeting(QWidget* parent,
                                    const QString& channelId,
                                    const QString& rootId)
{
    if (channelId.isEmpty()) {
        showError(parent,
                  tr("Open a channel or conversation before starting a KTalk meeting."));
        return;
    }
    if (!isAvailable()) {
        showError(parent, tr("KTalk integration is not available on this server."));
        return;
    }

    QMessageBox dialog(QMessageBox::Question,
                       tr("Start KTalk Meeting"),
                       rootId.isEmpty()
                           ? tr("Are you sure you want to start a call in this conversation?")
                           : tr("Are you sure you want to start a call in this thread?"),
                       QMessageBox::Cancel,
                       parent);
    auto* callWithSound = new QCheckBox(tr("Call with sound"), &dialog);
    dialog.setCheckBox(callWithSound);
    QPushButton* callButton = dialog.addButton(tr("Call"), QMessageBox::AcceptRole);
    dialog.setDefaultButton(callButton);

    const QPointer<KTalkIntegration> guard(this);
    const QPointer<QWidget> parentGuard(parent);
    dialog.exec();
    if (!guard || dialog.clickedButton() != callButton) {
        return;
    }

    // The web UI labels this option "Call with sound" while the plugin API
    // names the field call_everyone. Preserve that wire behaviour.
    service_.startMeeting(channelId, rootId, callWithSound->isChecked(),
        [guard, parentGuard](const QString& error, const QUrl& url) {
            if (!guard)
                return;
            if (!error.isEmpty())
                guard->showError(parentGuard.data(), error);
            else if (!QDesktopServices::openUrl(url))
                guard->showError(parentGuard.data(), tr("Could not open the KTalk meeting."));
        });
}

void KTalkIntegration::showError(QWidget* parent, const QString& message)
{
    QMessageBox::warning(parent, tr("KTalk"), message);
}

} // namespace Mattermost
