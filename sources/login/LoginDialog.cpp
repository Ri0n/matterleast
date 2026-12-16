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

#include <iostream>
#include <QCheckBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include "LoginDialog.h"
#include "ui_LoginDialog.h"

#include "backend/Account.h"
#include "backend/LoginHintProbe.h"
#include "ui/IconUtils.h"

namespace Mattermost {

LoginDialog::LoginDialog(QWidget* parent, const QString& server,
                         const QString& login, Account* account)
    : QDialog(parent)
    , _account(account)
    , ui(new Ui::LoginDialog)
{
    setAttribute(Qt::WA_DeleteOnClose);
    ui->setupUi(this);
    connect(ui->cancel_pushButton, &QPushButton::clicked,
            this, &QDialog::reject);
    ui->loginInProgressLabel->setText(tr("Signing in…"));

    if (account) {
        connect(account, &Account::loginNetworkError, this, &LoginDialog::onNetworkError);
        connect(account, &Account::loginHttpError, this, &LoginDialog::onHttpError);
        connect(account, &Account::stateChanged, this, [this] {
            if (_signingIn && _account->state() == AccountConnectionState::Disconnected) {
                _signingIn = false;
                setError(tr("Sign-in cancelled."));
                ui->loginInProgressLabel->hide();
            }
            if (!_signingIn && _editingExisting)
                updateCredentialFields();
        });
        connect(this, &QDialog::rejected, this, &LoginDialog::cancelLogin);
    }

    ui->domain_lineEdit->setText(server.isEmpty()
        ? QStringLiteral("https://") : server);
    ui->username_lineEdit->setText(login);
    auto* hintProbe = new LoginHintProbe(this);
    const auto applyHint = [this](const QString& hint) {
        ui->username_label->setTextFormat(Qt::PlainText);
        ui->username_label->setText(hint);
        ui->username_lineEdit->setPlaceholderText(hint);
    };
    const auto probe = [this, hintProbe, applyHint] {
        hintProbe->request(ui->domain_lineEdit->text(), applyHint);
    };
    connect(ui->domain_lineEdit, &QLineEdit::textChanged, this, [hintProbe, applyHint] {
        hintProbe->cancel();
        applyHint(LoginHintProbe::genericHint());
    });
    connect(ui->domain_lineEdit, &QLineEdit::editingFinished, this, probe);
    probe();
    // Add and Edit share the same credential form. The optional friendly
    // alias does not affect the server/user authentication identity.
    auto* aliasLabel = new QLabel(tr("Display name"), this);
    _displayName = new QLineEdit(this);
    _displayName->setObjectName(QStringLiteral("serverDisplayName"));
    _displayName->setPlaceholderText(tr("Optional server name"));
    ui->gridLayout->addWidget(aliasLabel, 1, 0);
    ui->gridLayout->addWidget(_displayName, 1, 1);
    _serverUserInfo = new QLabel(this);
    _serverUserInfo->setObjectName(QStringLiteral("serverUserIdInfo"));
    _serverUserInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
    _serverUserInfo->setWordWrap(true);
    _serverUserInfo->hide();
    ui->gridLayout->addWidget(_serverUserInfo, 5, 0, 1, 2);

    _tokenMode = new QCheckBox(tr("Use personal access token"), this);
    _tokenMode->setObjectName(QStringLiteral("personalAccessTokenCheck"));
    ui->gridLayout->addWidget(_tokenMode, 2, 1);
    // Runtime-created fields otherwise follow the dialog buttons.
    setTabOrder(ui->domain_lineEdit, _displayName);
    setTabOrder(_displayName, _tokenMode);
    setTabOrder(_tokenMode, ui->username_lineEdit);
    setTabOrder(ui->username_lineEdit, ui->password_lineEdit);
    setTabOrder(ui->password_lineEdit, ui->cancel_pushButton);
    setTabOrder(ui->cancel_pushButton, ui->login_pushButton);
    ui->domain_lineEdit->setFocus();
    connect(_tokenMode, &QCheckBox::toggled, this, [this](bool enabled) {
        ui->password_label->setText(enabled ? tr("Token") : tr("Password"));
        ui->password_lineEdit->clear();
        updateCredentialFields();
    });

    ui->icon->setPixmap(IconUtils::applicationIcon().pixmap(QSize(48, 48)));
    ui->loginInProgressLabel->hide();
}

void LoginDialog::configureExistingAccount(const QString& name,
                                           const QString& userId)
{
    _editingExisting = true;
    _displayName->setText(name);
    _originalServer = ui->domain_lineEdit->text().trimmed();
    _originalLogin = ui->username_lineEdit->text().trimmed();
    ui->titleLabel->setText(tr("Edit server"));
    ui->login_pushButton->setText(tr("Save"));
    if (!userId.isEmpty()) {
        _serverUserInfo->setText(tr("Server user ID: %1").arg(userId));
        _serverUserInfo->show();
    }
    updateCredentialFields();
}

void LoginDialog::updateCredentialFields()
{
    if (_signingIn)
        return;
    // A background restore may finish while the editor is open. Never
    // replace a live session through the credential form.
    const bool connected = _editingExisting && _account && _account->backend();
    ui->domain_lineEdit->setReadOnly(connected);
    ui->username_lineEdit->setReadOnly(connected);
    ui->password_lineEdit->setEnabled(!connected);
    _tokenMode->setEnabled(!connected);
    ui->password_lineEdit->setPlaceholderText(connected
        ? tr("Disconnect to change server URL or credentials")
        : _tokenMode->isChecked() ? tr("Personal access token") : tr("Password"));
    ui->password_lineEdit->setToolTip(_editingExisting && !connected
        ? tr("Leave empty to keep saved credentials.") : QString());
}

QString LoginDialog::displayName() const
{
    return _displayName ? _displayName->text().trimmed() : QString();
}

LoginDialog::~LoginDialog()
{
    cancelLogin();
    delete ui;
}

void LoginDialog::cancelLogin()
{
    if (!_signingIn)
        return;
    _signingIn = false;
    if (_account)
        _account->cancelLogin();
}

void LoginDialog::on_login_pushButton_clicked()
{
    if (_signingIn)
        return;
    BackendLoginData credentials;
    credentials.domain = ui->domain_lineEdit->text().trimmed();
    credentials.username = ui->username_lineEdit->text().trimmed();
    const bool serverChanged = _editingExisting && credentials.domain != _originalServer;
    const bool loginChanged = _editingExisting && credentials.username != _originalLogin;
    const bool hasSecret = !ui->password_lineEdit->text().isEmpty();
    if (_editingExisting && !serverChanged && !loginChanged && !hasSecret) {
        // Alias-only edit: no authentication, token mutation or Backend.
        _credentialsSubmitted = false;
        accept();
        return;
    }
    if (_editingExisting && !_account) {
        setError(tr("This account is no longer available."));
        return;
    }
    if (_account && _account->backend()) {
        setError(tr("Disconnect to change server URL or credentials"));
        return;
    }
    if (_account && _account->loginInProgress()) {
        setError(tr("A connection attempt is already in progress. Please wait or disconnect first."));
        return;
    }
    if ((serverChanged || loginChanged) && !hasSecret) {
        setError(tr("Enter your password or access token to verify the changed login settings."));
        return;
    }
    if (_tokenMode->isChecked())
        credentials.token = ui->password_lineEdit->text();
    else
        credentials.password = ui->password_lineEdit->text();
    switch (Account::validateCredentials(credentials)) {
    case Account::CredentialError::InvalidServer:
        setError(tr("Enter a valid http:// or https:// server URL."));
        return;
    case Account::CredentialError::MissingCredentials:
        setError(tr("Enter your username and password or access token."));
        return;
    case Account::CredentialError::None:
        break;
    }
    if (!_account) {
        // New server setup: never perform a login while the modal form is
        // open. AccountManager now owns connection progress and failures.
        _submittedCredentials = credentials;
        _credentialsSubmitted = true;
        accept();
        return;
    }
    _signingIn = true;
    showLoginProgress();
    const QPointer<LoginDialog> guard(this);
    _account->login(credentials, displayName(), [guard](bool accepted, const QString& duplicateId) {
        if (!guard || !guard->_signingIn)
            return;
        guard->_signingIn = false;
        if (accepted) {
            guard->_credentialsSubmitted = true;
            guard->accept();
        } else {
            const auto failure = guard->_account->lastLoginFailure();
            guard->setError(!duplicateId.isEmpty()
                ? tr("These credentials belong to another configured account.")
                : failure.summary.isEmpty() ? tr("Login failed.") : failure.summary);
            if (duplicateId.isEmpty() && !failure.details.isEmpty()) {
                const auto tooltip = failure.details.toHtmlEscaped()
                    .replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
                guard->ui->error_label->setToolTip(QStringLiteral("<qt>%1</qt>").arg(tooltip));
            }
            guard->ui->loginInProgressLabel->hide();
        }
    }, Account::TokenPersistence::BestEffort, serverChanged);
}

void LoginDialog::showLoginProgress()
{
    ui->domain_lineEdit->setEnabled(false);
    ui->username_lineEdit->setEnabled(false);
    ui->password_lineEdit->setEnabled(false);
    ui->login_pushButton->setEnabled(false);
    _tokenMode->setEnabled(false);
    ui->error_label->clear();
    ui->error_label->setToolTip({});
    ui->loginInProgressLabel->show();
}

void LoginDialog::onNetworkError(uint32_t errorNumber,
                                 const QString& errorText)
{
    Q_UNUSED(errorNumber);
    if (!_signingIn) return;
    setError(tr("Network error: %1").arg(errorText));
    ui->loginInProgressLabel->hide();
}

void LoginDialog::onHttpError(uint32_t errorNumber,
                              const QString& errorText)
{
    if (!_signingIn) return;
    setError(tr("HTTP error %1: %2").arg(errorNumber).arg(errorText));
    ui->loginInProgressLabel->hide();
}

void LoginDialog::setError (const QString& errorStr)
{
    ui->domain_lineEdit->setEnabled(true);
    ui->username_lineEdit->setEnabled(true);
    ui->password_lineEdit->setEnabled(true);
    ui->login_pushButton->setEnabled(true);
    _tokenMode->setEnabled(true);
    updateCredentialFields();
    ui->login_pushButton->setText(_editingExisting ? tr("Save") : tr("Sign in"));

    ui->error_label->setToolTip({});
    ui->error_label->setTextFormat(Qt::PlainText);
    ui->error_label->setText (errorStr);
}

} /* namespace Mattermost */

