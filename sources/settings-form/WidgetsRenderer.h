// Copyright (c) 2026 Sergei Ilinykh
// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include <functional>

class QWidget;
namespace SettingsForm {
class Form;
using FieldAction = std::function<void(const QString& key)>;
QWidget* renderWidgets(Form& form, const QString& page, QWidget* parent = nullptr,
                       FieldAction action = {});
}
