// SPDX-License-Identifier: MIT
#pragma once
class QStackedWidget;
namespace Mattermost {
class AccountManager;
bool isFirstRunActive(const QStackedWidget& stack);
void showFirstRun(QStackedWidget& stack, AccountManager& accounts);
}
