// SPDX-License-Identifier: MIT
#pragma once
class QStackedWidget;
namespace Mattermost {
class AccountManager;
void showFirstRun(QStackedWidget& stack, AccountManager& accounts);
}
