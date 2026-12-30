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

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include "LoginDialog.h"
#include "DesktopSso.h"
#include "backend/ActiveDirectory.h"
#include <QDesktopServices>
#include <QInputDialog>
#include <QStandardPaths>
#include "ui_LoginDialog.h"

#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/Backend.h"
#include "backend/LoginHintProbe.h"
#include "ui/IconUtils.h"
#include "ui/ThemeIconWidgets.h"

namespace Mattermost {

namespace {

class TokenDialog final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(TokenDialog)
public:
    TokenDialog(Backend& backend, QWidget* parent) : QDialog(parent)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(QStringLiteral("createPersonalAccessToken"));
        setWindowTitle(tr("Personal access token"));
        auto* box = new QVBoxLayout(this);
        auto* info = new QLabel(tr("Anyone with this token can act as you. Enter a description to identify it later."), this);
        info->setWordWrap(true);
        info->setMinimumWidth(300);
        box->addWidget(info);
        auto* field = new QLineEdit(this);
        field->setPlaceholderText(tr("Token description"));
        field->setAccessibleName(field->placeholderText());
        box->addWidget(field);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        auto* create = buttons->addButton(tr("Create token"), QDialogButtonBox::ActionRole);
        create->setObjectName(QStringLiteral("createToken"));
        create->setEnabled(false);
        box->addWidget(buttons);
        connect(field, &QLineEdit::textChanged, create, [create](const QString& text) {
            create->setEnabled(!text.trimmed().isEmpty());
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &TokenDialog::reject);
        connect(&backend, &Backend::sessionEnding, this, [this] { done(Rejected); });
        connect(&backend, &QObject::destroyed, this, [this] { done(Rejected); });
        connect(create, &QPushButton::clicked, this, [this, &backend, field, info, buttons, create] {
            if (busy)
                return;
            busy = true;
            field->setEnabled(false);
            buttons->setEnabled(false);
            info->setText(tr("Creating token…"));
            backend.createPersonalAccessToken(field->text(),
                [guard = QPointer<TokenDialog>(this), field, info, buttons, create]
                (Backend::TokenResult result, const QString& secret) {
                    if (!guard || !guard->isVisible())
                        return;
                    guard->busy = false;
                    buttons->setEnabled(true);
                    field->setEnabled(true);
                    if (result != Backend::TokenResult::Created) {
                        if (result == Backend::TokenResult::Denied)
                            info->setText(tr("This server does not allow your account to create tokens."));
                        else if (result == Backend::TokenResult::InvalidDescription)
                            info->setText(tr("Enter a description of up to 255 UTF-8 bytes."));
                        else
                            info->setText(tr("No token received. Check your tokens in Mattermost before trying again."));
                        field->setFocus();
                        return;
                    }
                    info->setText(tr("Save this token now. You cannot view it again after closing this window."));
                    field->setReadOnly(true);
                    field->setAccessibleName(tr("Personal access token"));
                    field->setEchoMode(QLineEdit::Password);
                    field->setText(secret);
                    create->hide();
                    buttons->removeButton(create);
                    create->deleteLater();
                    buttons->setStandardButtons(QDialogButtonBox::Close);
                    auto* copy = buttons->addButton(tr("Copy token"), QDialogButtonBox::ActionRole);
                    connect(copy, &QPushButton::clicked, guard.data(), [field, copy] {
                        QApplication::clipboard()->setText(field->text());
                        copy->setText(tr("Copied"));
                    });
                    auto* show = new QCheckBox(tr("Show token"), guard.data());
                    static_cast<QVBoxLayout*>(guard->layout())->insertWidget(2, show);
                    connect(show, &QCheckBox::toggled, field, [field](bool checked) {
                        field->setEchoMode(checked ? QLineEdit::Normal : QLineEdit::Password);
                    });
                    copy->setFocus();
                });
        });
    }

    void reject() override
    {
        if (!busy)
            QDialog::reject();
    }

private:
    bool busy = false;
};

} // namespace

LoginDialog::LoginDialog(QWidget* parent, const QString& server,
                         const QString& login, Account* account)
    : QDialog(parent)
    , _account(account)
    , ui(new Ui::LoginDialog)
{
    setAttribute(Qt::WA_DeleteOnClose);
    ui->setupUi(this);
    auto* tokens = new ThemeIconButton(this);
    tokens->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/add"));
    tokens->setProperty(ThemeIconToolbarProperty, true);
    tokens->setFixedSize(28, 28);
    tokens->setIconSize(QSize(20, 20));
    tokens->setToolTip(tr("Create personal access token"));
    tokens->setAccessibleName(tokens->toolTip());
    tokens->setAutoDefault(false);
    tokens->setObjectName(QStringLiteral("personalAccessTokens"));
    tokens->hide();
    ui->passwordRow->addWidget(tokens);
    connect(tokens, &QPushButton::clicked, this, [this] {
        auto* session = _account ? _account->backend() : nullptr;
        if (session && session->canCreatePersonalAccessToken())
            (new TokenDialog(*session, this))->open();
    });
    _tokens = tokens;
    connect(ui->cancel_pushButton, &QPushButton::clicked,
            this, &QDialog::reject);
    ui->loginInProgressLabel->setText(tr("Signing in…"));

    _save = new QPushButton(tr("Save without signing in"), this);
    _save->setObjectName(QStringLiteral("saveWithoutLogin"));
    _save->setAutoDefault(false);
    _save->hide();
    ui->horizontalLayout->insertWidget(0, _save);
    connect(_save, &QPushButton::clicked, this, &LoginDialog::saveWithoutLogin);
    connect(this, &QDialog::rejected, this, &LoginDialog::cancelLogin);
    if (account) observeAccount(*account);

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
        hintProbe->request(ui->domain_lineEdit->text(), applyHint, _offerSso);
    };
    connect(ui->domain_lineEdit, &QLineEdit::textChanged, this, [hintProbe, applyHint] {
        hintProbe->cancel();
        applyHint(LoginHintProbe::genericHint());
    });
    connect(ui->domain_lineEdit, &QLineEdit::textChanged, ui->password_lineEdit, &QLineEdit::clear);
    connect(ui->domain_lineEdit, &QLineEdit::textChanged, this, &LoginDialog::updateCredentialFields);
    connect(ui->username_lineEdit, &QLineEdit::textChanged, this, &LoginDialog::updateCredentialFields);
    connect(ui->domain_lineEdit, &QLineEdit::editingFinished, this, probe);
    probe();
    ui->serverUserIdLabel->hide();
    ui->serverUserIdInfo->hide();
    // A palette-aware frame keeps every editor identifiable even in styles
    // that draw the native line-edit panel only while focused.
    for (auto* edit : {ui->domain_lineEdit, ui->serverDisplayName,
                       ui->username_lineEdit, ui->password_lineEdit,
                       ui->serverUserIdInfo}) {
        edit->setFocusPolicy(Qt::StrongFocus);
        edit->setFrame(true);
        edit->setStyleSheet(QStringLiteral(
            "QLineEdit { background: palette(base); color: palette(text);"
            " border: 1px solid palette(mid); border-radius: 4px; padding: 4px 6px; }"
            " QLineEdit:focus { border-color: palette(highlight); }"
            " QLineEdit:read-only { background: palette(window); }"));
    }
    ui->domain_lineEdit->setFocus();
    connect(ui->personalAccessTokenCheck, &QCheckBox::toggled, this, [this](bool enabled) {
        ui->password_label->setText(enabled ? tr("Token") : tr("Password"));
        ui->password_lineEdit->clear();
        updateCredentialFields();
    });

    ui->icon->setPixmap(IconUtils::applicationIcon().pixmap(QSize(48, 48)));
    ui->loginInProgressLabel->hide();
}

void LoginDialog::embed()
{
    setWindowFlags(Qt::Widget);
    setupFirstSignIn();
    setAttribute(Qt::WA_DeleteOnClose, false);
    ui->cancel_pushButton->hide();
    ui->mirrorsLabel->hide();
    ui->mirrorsEdit->hide();
    ui->titleLabel->setWordWrap(true);
    setFocusProxy(ui->domain_lineEdit);
    connect(ui->domain_lineEdit, &QLineEdit::returnPressed, this, [this] {
        if (!ui->password_lineEdit->text().isEmpty()) ui->login_pushButton->click();
        else ui->username_lineEdit->setFocus();
    });
    for (auto* field : {ui->serverDisplayName, ui->username_lineEdit, ui->password_lineEdit})
        connect(field, &QLineEdit::returnPressed, ui->login_pushButton, &QPushButton::click);
}

void LoginDialog::setupFirstSignIn()
{
    auto* sso = new DesktopSso(this);
    auto* provider = new QPushButton(tr("Sign in with SSO"), this);
    provider->setObjectName(QStringLiteral("firstLoginSso"));
    provider->setAutoDefault(false);
    provider->hide();
    auto* paste = new QPushButton(tr("Paste return URL from browser"), this);
    paste->setObjectName(QStringLiteral("firstLoginPasteReturnUrl"));
    paste->setAutoDefault(false);
    paste->hide();
    const int row = ui->verticalLayout->indexOf(ui->error_label);
    ui->verticalLayout->insertWidget(row, provider);
    ui->verticalLayout->insertWidget(row + 1, paste);
    setTabOrder(ui->password_lineEdit, provider);
    setTabOrder(provider, paste);
    setTabOrder(paste, ui->login_pushButton);
    const auto cancel = [sso, paste] {
        sso->stop();
        paste->hide();
    };
    connect(ui->login_pushButton, &QPushButton::clicked, this, cancel);
    connect(ui->domain_lineEdit, &QLineEdit::textChanged, this, [=] {
        cancel();
        provider->hide();
    });
    for (auto* field : {ui->username_lineEdit, ui->password_lineEdit})
        connect(field, &QLineEdit::textEdited, this, cancel);
    connect(ui->personalAccessTokenCheck, &QCheckBox::toggled, this, cancel);
    connect(ui->login_pushButton, &QPushButton::clicked, this, [this] { _autoAttempted = true; });
    connect(paste, &QPushButton::clicked, this, [=] {
        const auto url = QUrl(QApplication::clipboard()->text().trimmed(), QUrl::StrictMode);
        if (!sso->receive(url))
            setError(tr("Use the return URL from this sign-in attempt."));
        else
            paste->hide();
    });
    connect(provider, &QPushButton::clicked, this, [=] {
        if (_signingIn) return;
        const auto base = DesktopSso::baseUrl(ui->domain_lineEdit->text());
        if (base.isEmpty()) return;
        const auto paths = provider->property("paths").toStringList();
        if (paths.isEmpty()) return;
        QString path = paths.first();
        if (paths.size() > 1) {
            QStringList names;
            for (const auto& route : paths)
                names << BrowserSso::providerName(route);
            const auto choice = QInputDialog::getItem(this, tr("Sign in with SSO"),
                tr("Choose a provider"), names, 0, false);
            if (!names.contains(choice)) return;
            path = paths.at(names.indexOf(choice));
        }
        ui->error_label->clear();
        const auto url = sso->begin(base, path, [this, paste](const BackendLoginData& credentials) {
            paste->hide();
            if (_signingIn || !isVisible()) return;
            if (credentials.token.isEmpty()) {
                setError(tr("SSO did not finish. Try again or sign in manually."));
                return;
            }
            signIn(credentials);
        });
        if (QDesktopServices::openUrl(url)) {
            paste->show();
        } else {
            cancel();
            setError(tr("Could not open the browser."));
        }
    });

    const auto offer = [this, provider](const QJsonObject& config, bool automatic) {
        const auto paths = DesktopSso::providers(config);
        if (_signingIn || paths.isEmpty()) return;
        provider->setProperty("paths", paths);
        provider->show();
        if (automatic && BrowserSso::autoStart(config, paths)
            && isVisible()
            && ui->password_lineEdit->text().isEmpty() && !ui->personalAccessTokenCheck->isChecked())
            provider->click();
    };
    auto* discovery = new LoginHintProbe(this);
    const auto abandon = [discovery] {
        discovery->setProperty("edited", true);
        discovery->cancel();
    };
    for (auto* field : {ui->domain_lineEdit, ui->username_lineEdit, ui->password_lineEdit, ui->serverDisplayName})
        connect(field, &QLineEdit::textEdited, this, abandon);
    connect(ui->personalAccessTokenCheck, &QCheckBox::toggled, this, abandon);
    connect(ui->login_pushButton, &QPushButton::clicked, this, abandon);
    _offerSso = [this, offer](const QJsonObject& config) {
        if (!DesktopSso::baseUrl(ui->domain_lineEdit->text()).isEmpty()) {
            const bool automatic = !_autoAttempted
                && !ui->username_lineEdit->isModified() && !ui->password_lineEdit->isModified();
            _autoAttempted = true;
            offer(config, automatic);
        }
    };
    const auto discover = [this, discovery, offer](const QString& domain, const QString& login) {
        if (discovery->property("edited").toBool() || _signingIn) return;
        if (!login.isEmpty()) ui->username_lineEdit->setText(login);
        auto address = qEnvironmentVariable("MATTERLEAST_SERVER_URL").trimmed();
        if (address.isEmpty() && !domain.isEmpty()) address = "https://mattermost." + domain;
        const auto base = DesktopSso::baseUrl(address);
        if (base.isEmpty()) return;
        discovery->request(base.toString(), [](const QString&) {}, [=](const QJsonObject& config) {
            if (_signingIn || discovery->property("edited").toBool()
                || !config.contains("EnableSignInWithUsername")
                || DesktopSso::baseUrl(config.value("SiteURL").toString()) != base) return;
            ui->domain_lineEdit->setText(base.toString());
            const auto hint = LoginHintProbe::hint(config);
            ui->username_label->setText(hint);
            ui->username_lineEdit->setPlaceholderText(hint);
            _autoAttempted = true;
            offer(config, true);
        });
    };
    if (QStandardPaths::isTestModeEnabled()) return;
    QTimer::singleShot(0, this, [this, discover] {
        if (!qEnvironmentVariableIsEmpty("MATTERLEAST_SERVER_URL")) {
            discover({}, {});
            return;
        }
#ifdef MATTERLEAST_HAS_DIRECTORY
        ActiveDirectory::localIdentity(this, discover);
#endif
    });
}

void LoginDialog::reject()
{
    if (isWindow())
        QDialog::reject();
}

Account* LoginDialog::editingAccount() const
{
    return _account.data();
}

void LoginDialog::configureNewAccount(AccountManager& manager)
{
    _manager = &manager;
    updateCredentialFields();
}

void LoginDialog::observeAccount(Account& account)
{
    _account = &account;
    connect(&account, &Account::stateChanged, this, [this] {
        if (_signingIn && _account->state() == AccountConnectionState::Disconnected) {
            _signingIn = false;
            setError(tr("Sign-in cancelled."));
            ui->loginInProgressLabel->hide();
        }
        if (!_signingIn && _editingExisting)
            updateCredentialFields();
    });
}

void LoginDialog::configureExistingAccount(const QString& name,
                                           const QString& userId)
{
    _editingExisting = true;
    if (_account && _account->record()) {
        ui->mirrorsEdit->setPlainText(_account->record()->connectionMirrors().join(QLatin1Char('\n')));
        const auto credentials = _account->retryCredentials();
        if (credentials.domain == ui->domain_lineEdit->text()
            && credentials.username == ui->username_lineEdit->text()) {
            ui->personalAccessTokenCheck->setChecked(!credentials.token.isEmpty());
            ui->password_lineEdit->setText(credentials.token.isEmpty() ? credentials.password : credentials.token);
        }
        if (!_account->lastLoginFailure().summary.isEmpty())
            showFailure();
    }
    ui->serverDisplayName->setText(name);
    const auto title = tr("Edit server");
    ui->titleLabel->setText(title);
    setWindowTitle(title);
    if (!userId.isEmpty()) {
        ui->serverUserIdInfo->setText(userId);
        ui->serverUserIdInfo->setCursorPosition(0);
        // Mattermost IDs normally contain 26 characters. Fit them without
        // forcing an arbitrarily wide dialog for an unexpected long value.
        const auto metrics = ui->serverUserIdInfo->fontMetrics();
        ui->serverUserIdInfo->setMinimumWidth(
            qMin(metrics.horizontalAdvance(userId), metrics.horizontalAdvance(QString(32, QLatin1Char('M')))) + 20);
        ui->serverUserIdLabel->show();
        ui->serverUserIdInfo->show();
    }
    updateCredentialFields();
    // Fit all visible rows, including the newly revealed ID, at the current
    // font/style rather than relying on the add-server form's initial size.
    layout()->activate();
    resize(size().expandedTo(sizeHint()));
}

void LoginDialog::updateCredentialFields()
{
    if (_signingIn)
        return;
    // A background restore may finish while the editor is open. Never
    // replace a live session through the credential form.
    const bool connected = _editingExisting && _account && _account->backend();
    auto* session = connected ? _account->backend() : nullptr;
    if (session)
        connect(session, &Backend::personalAccessTokenAvailabilityChanged,
                this, &LoginDialog::updateCredentialFields, Qt::UniqueConnection);
    _tokens->setVisible(session && session->canCreatePersonalAccessToken());
    ui->domain_lineEdit->setReadOnly(connected);
    ui->username_lineEdit->setReadOnly(connected);
    ui->serverDisplayName->setEnabled(true);
    ui->serverDisplayName->setReadOnly(false);
    ui->password_lineEdit->setReadOnly(false);
    ui->password_lineEdit->setEnabled(!connected);
    ui->personalAccessTokenCheck->setEnabled(!connected);
    ui->password_lineEdit->setPlaceholderText(connected
        ? tr("Disconnect to change server URL or credentials")
        : ui->personalAccessTokenCheck->isChecked() ? tr("Personal access token") : tr("Password"));
    const auto* record = _account ? _account->record() : nullptr;
    const bool credentialsRequired = !connected && (!_editingExisting || !record
        || record->hasPendingConfiguration() || !record->hasConnectionIdentity()
        || record->serverBaseUrl != ui->domain_lineEdit->text().trimmed()
        || record->loginName != ui->username_lineEdit->text().trimmed());
    _save->setVisible(credentialsRequired && (_editingExisting || _manager));
    ui->login_pushButton->setText(credentialsRequired ? tr("Sign in") : tr("Save"));
    ui->password_lineEdit->setToolTip(!credentialsRequired && !connected
        ? tr("Leave empty to keep saved credentials.") : QString());
}

QString LoginDialog::displayName() const
{
    return ui->serverDisplayName->text().trimmed();
}

LoginDialog::~LoginDialog()
{
    // QDialog hides the window in its destructor, which can emit
    // editingFinished after the generated UI wrapper has been deleted.
    disconnect(ui->domain_lineEdit, nullptr, this, nullptr);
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

bool LoginDialog::readMirrors()
{
    const auto parsed = WorkspaceLayout::parseMirrors(ui->mirrorsEdit->toPlainText());
    if (!parsed) {
        setError(tr("Enter one HTTP or HTTPS mirror URL per line without credentials, query or fragment."));
        ui->mirrorsEdit->setFocus();
        return false;
    }
    _mirrors = *parsed;
    return true;
}

void LoginDialog::saveWithoutLogin()
{
    if (_signingIn || !readMirrors()) return;
    const auto server = ui->domain_lineEdit->text().trimmed();
    const auto login = ui->username_lineEdit->text().trimmed();
    if (server.isEmpty() || login.isEmpty()) {
        setError(tr("Enter a server URL and username."));
        return;
    }
    auto* item = _account.data();
    if (!item && _manager) item = _manager->createAccount();
    if (!item || !item->saveConfiguration(server, login, displayName(), _mirrors)) {
        if (item && !_account) _manager->discardUnconfiguredAccount(item);
        setError(tr("Could not save server settings."));
        return;
    }
    _credentialsSubmitted = false;
    accept();
}

void LoginDialog::on_login_pushButton_clicked()
{
    if (_signingIn || !readMirrors()) return;
    BackendLoginData credentials;
    credentials.domain = ui->domain_lineEdit->text().trimmed();
    credentials.username = ui->username_lineEdit->text().trimmed();
    const auto* record = _account ? _account->record() : nullptr;
    const bool hasSecret = !ui->password_lineEdit->text().isEmpty();
    if (_editingExisting && record && record->hasConnectionIdentity() && !record->hasPendingConfiguration()
        && credentials.domain == record->serverBaseUrl && credentials.username == record->loginName && !hasSecret) {
        if (!_account || !_account->saveServerSettings(displayName(), _mirrors)) {
            setError(tr("Could not save server settings."));
            return;
        }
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
    if (_account && _account->loginInProgress() && !_account->readingSavedToken()) {
        setError(tr("A connection attempt is already in progress. Please wait or disconnect first."));
        return;
    }
    if (_editingExisting && !hasSecret) {
        setError(tr("Enter your password or access token to verify the changed login settings."));
        return;
    }
    if (ui->personalAccessTokenCheck->isChecked())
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
    signIn(credentials);
}

void LoginDialog::signIn(const BackendLoginData& credentials)
{
    if (!_account && isWindow()) {
        _submittedCredentials = credentials;
        _credentialsSubmitted = true;
        accept();
        return;
    }
    if (!_account && _manager) observeAccount(*_manager->createAccount());
    if (!_account) {
        setError(tr("This account is no longer available."));
        return;
    }
    // A pending endpoint still has to verify against the original identity.
    const auto* record = _account->record();
    const bool serverChanged = record && record->hasConnectionIdentity()
        && credentials.domain != record->serverBaseUrl;
    _signingIn = true;
    showLoginProgress();
    const QPointer<LoginDialog> guard(this);
    _account->login(credentials, displayName(), [guard](bool accepted, const QString& duplicateId) {
        if (!guard || !guard->_signingIn)
            return;
        guard->_signingIn = false;
        if (accepted) {
            guard->_credentialsSubmitted = true;
            if (guard->isWindow()) guard->accept();
        } else {
            guard->showFailure(duplicateId);
        }
    }, Account::TokenPersistence::BestEffort, serverChanged, _mirrors);
}

void LoginDialog::showFailure(const QString& duplicateId)
{
    ui->loginInProgressLabel->hide();
    if (!_account) {
        setError(tr("This account is no longer available."));
        return;
    }
    const auto failure = _account->lastLoginFailure();
    setError(!duplicateId.isEmpty()
        ? tr("These credentials belong to another configured account.")
        : failure.summary.isEmpty() ? tr("Login failed.") : failure.summary);
    if (duplicateId.isEmpty() && !failure.details.isEmpty()) {
        const auto tooltip = failure.details.toHtmlEscaped()
            .replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        ui->error_label->setToolTip(QStringLiteral("<qt>%1</qt>").arg(tooltip));
    }
}

void LoginDialog::showLoginProgress()
{
    ui->domain_lineEdit->setEnabled(false);
    ui->mirrorsEdit->setEnabled(false);
    ui->serverDisplayName->setEnabled(false);
    ui->username_lineEdit->setEnabled(false);
    ui->password_lineEdit->setEnabled(false);
    ui->login_pushButton->setEnabled(false);
    _save->hide();
    ui->personalAccessTokenCheck->setEnabled(false);
    ui->error_label->clear();
    ui->error_label->setToolTip({});
    ui->loginInProgressLabel->show();
}

void LoginDialog::setError (const QString& errorStr)
{
    ui->mirrorsEdit->setEnabled(true);
    ui->domain_lineEdit->setEnabled(true);
    ui->serverDisplayName->setEnabled(true);
    ui->username_lineEdit->setEnabled(true);
    ui->password_lineEdit->setEnabled(true);
    ui->login_pushButton->setEnabled(true);
    ui->personalAccessTokenCheck->setEnabled(true);
    updateCredentialFields();

    ui->error_label->setToolTip({});
    ui->error_label->setTextFormat(Qt::PlainText);
    ui->error_label->setText (errorStr);
}

} /* namespace Mattermost */
