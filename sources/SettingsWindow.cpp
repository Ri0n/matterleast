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

#include <QFormLayout>
#include <QFrame>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QGroupBox>
#include <QLabel>
#include <QScrollArea>
#include <QTabWidget>
#include <QVBoxLayout>

#include "Settings.h"
#include "ui/FontSettingsWidget.h"
#include "options/MLOptions.h"
#include "options/ApplicationSettings.h"
#include "settings-form/WidgetsRenderer.h"
#include "ui_SettingsWindow.h"

namespace Mattermost {
namespace {

QLabel* makeDescription(QWidget* parent, const QString& text)
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    return label;
}

} // namespace

SettingsWindow::SettingsWindow(QWidget *parent) :
    QDialog(parent),
    ui(new Ui::SettingsWindow)
{
    ui->setupUi(this);
    auto* options = MLOptions::instance();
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
        if (id == QLatin1String("appearance")) {
            auto* appearancePage = page;
            auto* appearanceLayout = layout;
            auto* fontsGroup = new QGroupBox(tr("Fonts"), appearancePage);
            auto* fontsLayout = new QVBoxLayout(fontsGroup);
            QVector<FontSettingsWidget::Entry> fonts;
            const auto addFont = [&](const QString& id, const QString& label) {
                const QString key = QStringLiteral("font.") + id;
                const QString stored = options->optionObject<QString>(key, QString())->value().toString();
                originalFonts.insert(key, stored);
                fonts.push_back({id, label, stored.isEmpty() ? font().toString() : stored});
            };
            addFont(QStringLiteral("chat"), tr("Chat"));
            addFont(QStringLiteral("interface"), tr("Interface"));
            auto* fontEditor = new FontSettingsWidget(fonts, fontsGroup);
            fontsLayout->addWidget(fontEditor);
            connect(fontEditor, &FontSettingsWidget::fontChanged, this,
                    [options](const QString& id, const QString& serialized) {
                options->optionObject<QString>(QStringLiteral("font.") + id, QString())
                    ->setValue(serialized);
            });
            appearanceLayout->addWidget(fontsGroup);

            auto* codeFontGroup = new QGroupBox(tr("Code blocks"), appearancePage);
            auto* codeFontForm = new QFormLayout(codeFontGroup);
            auto* codeFontOption = options->optionObject<QString>(
                CODE_FONT_FAMILY, QString());
            _originalCodeFontFamily = codeFontOption->value().toString();
            auto* codeFontFamily = new QFontComboBox(codeFontGroup);
            codeFontFamily->setObjectName(QStringLiteral("codeFontFamily"));
            codeFontFamily->setFontFilters(QFontComboBox::MonospacedFonts);
            QFont initialCodeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
            if (!_originalCodeFontFamily.isEmpty()) {
                initialCodeFont.setFamily(_originalCodeFontFamily);
            }
            codeFontFamily->setCurrentFont(initialCodeFont);
            codeFontForm->addRow(tr("Font:"), codeFontFamily);
            appearanceLayout->addWidget(codeFontGroup);
            connect(codeFontFamily, &QFontComboBox::currentFontChanged, this,
                    [codeFontOption](const QFont& selectedFont) {
                codeFontOption->setValue(selectedFont.family());
            });

            appearanceLayout->addWidget(makeDescription(
                appearancePage,
                tr("Font changes are previewed immediately. "
                   "Cancel restores the previous fonts.")));
        }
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
    // Restore the interface first: an empty chat font falls back to it.
    MLOptions::instance()->optionObject<QString>(INTERFACE_FONT, QString())
        ->setValue(originalFonts.value(QString::fromLatin1(INTERFACE_FONT)));
    for (auto it = originalFonts.cbegin(); it != originalFonts.cend(); ++it) {
        if (it.key() == QLatin1String(INTERFACE_FONT)) continue;
        MLOptions::instance()->optionObject<QString>(it.key(), QString())
            ->setValue(it.value());
    }
    MLOptions::instance()
        ->optionObject<QString>(CODE_FONT_FAMILY, QString())
        ->setValue(_originalCodeFontFamily);
    QDialog::reject();
}

void SettingsWindow::applyNewSettings ()
{
    if (!applicationSettings_->apply())
        qWarning("Could not persist application settings");
}

} /* namespace Mattermost */
