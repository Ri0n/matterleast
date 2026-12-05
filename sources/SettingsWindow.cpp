/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "SettingsWindow.h"

#if defined(Q_OS_WIN) && !defined(MATTERLEAST_UPDATES_DISABLED)
#include "update/UpdateTrustPolicy.h"
#endif

#include <QFrame>
#include <QScrollArea>
#include <QTabWidget>
#include <QVBoxLayout>

#include "options/ApplicationSettings.h"
#include "settings-form/WidgetsRenderer.h"
#include "ui_SettingsWindow.h"

namespace Mattermost {
SettingsWindow::SettingsWindow(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::SettingsWindow)
{
    ui->setupUi(this);
    ApplicationSettingsFeatures features;
    features.desktop = true;
#ifdef MATTERLEAST_ENABLE_AI
    features.ai = true;
#endif
#if defined(Q_OS_WIN) && !defined(MATTERLEAST_UPDATES_DISABLED)
    if (updateChecksCompiled())
        features.updateChannelDefault = defaultUpdateChannelName();
#endif
    applicationSettings_ = createApplicationSettings(this, features);
    auto* tabs = new QTabWidget(this);
    for (const auto& entry : applicationSettings_->pages()) {
        const auto descriptor = entry.toMap();
        const auto id = descriptor.value("id").toString();
        auto* page = new QWidget(tabs);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(8);
        if (id == QLatin1String("ai"))
            page->setObjectName(QStringLiteral("aiSettingsTab"));
        layout->addWidget(SettingsForm::renderWidgets(*applicationSettings_, id, page), 1);
        auto* scroll = new QScrollArea(tabs);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        tabs->addTab(scroll, descriptor.value("title").toString());
    }
    ui->verticalLayout->insertWidget(0, tabs, 1);
}

SettingsWindow::~SettingsWindow()
{
    delete ui;
}

void SettingsWindow::reject()
{
    if (!applicationSettings_->discard())
        qWarning("Could not restore previewed settings");
    QDialog::reject();
}

void SettingsWindow::applyNewSettings ()
{
    if (!applicationSettings_->apply())
        qWarning("Could not persist application settings");
}

} /* namespace Mattermost */
