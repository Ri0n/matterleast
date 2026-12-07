// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QString>

class QWidget;
namespace SettingsForm {
class Form;
QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent = nullptr);
}
