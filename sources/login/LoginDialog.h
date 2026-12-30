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

#pragma once

#include <QDialog>
#include <QPointer>
#include <QJsonObject>
#include <functional>

#include "backend/types/BackendLoginData.h"

class QPushButton;

namespace Ui {
class LoginDialog;
}

namespace Mattermost {

class Account;
class AccountManager;

class LoginDialog: public QDialog {
	Q_OBJECT
public:
    // New-server forms collect credentials; existing accounts authenticate
    // directly through Account without exposing their network session.
    LoginDialog(QWidget* parent, const QString& server = {},
                const QString& login = {}, Account* account = nullptr);
    BackendLoginData submittedCredentials() const { return _submittedCredentials; }
    void configureNewAccount(AccountManager& manager);
    Account* editingAccount() const;
    void configureExistingAccount(const QString& name, const QString& userId);
    QStringList mirrors() const { return _mirrors; }
    QString displayName() const;
    bool submittedNewCredentials() const { return _credentialsSubmitted; }
	~LoginDialog ();
    void embed();
    void reject() override;
private slots:
	void on_login_pushButton_clicked();

private:
    bool readMirrors();
    void saveWithoutLogin();
    void signIn(const BackendLoginData& credentials);
    void showFailure(const QString& duplicateId = {});
    void observeAccount(Account& account);
    void setupFirstSignIn();
    std::function<void(const QJsonObject&)> _offerSso;
    bool _autoAttempted = false;
    QStringList _mirrors;
	void setError (const QString& errorStr);
    void showLoginProgress();
    void updateCredentialFields();

    void cancelLogin();
    QPushButton* _tokens = nullptr;
    QPushButton* _save = nullptr;
    QPointer<AccountManager> _manager;
    QPointer<Account> _account;
    BackendLoginData _submittedCredentials;
	Ui::LoginDialog*	ui;
    bool _editingExisting = false;
    bool _credentialsSubmitted = false;
    bool _signingIn = false;
};

} /* namespace Mattermost */
