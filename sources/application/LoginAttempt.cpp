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

#include "LoginAttempt.h"

#include <QDebug>
#include <QUrl>

#include "backend/Backend.h"

namespace Mattermost {

LoginAttempt::LoginAttempt(Backend& candidate, QObject* parent)
    : QObject(parent)
    , _candidate(&candidate)
{
    connect(&candidate, &Backend::onNetworkError, this,
            [this](uint32_t number, const QString& text) {
        if (!inProgress()) return;
        qWarning() << "Net error:" << number << text;
        emit networkError(number, text);
    });
    connect(&candidate, &Backend::onHttpError, this,
            [this](uint32_t number, const QString& text) {
        if (inProgress())
            emit httpError(number, text);
    });
    connect(&candidate, &QObject::destroyed, this, [this] {
        if (!inProgress()) return;
        _state = State::Idle;
        emit failed();
    });
}

LoginAttempt::~LoginAttempt()
{
    cancel();
}

LoginAttempt::CredentialError LoginAttempt::validate(const BackendLoginData& credentials)
{
    const QUrl endpoint(credentials.domain);
    if (!endpoint.isValid() || endpoint.host().isEmpty()
        || (endpoint.scheme() != QLatin1String("https")
            && endpoint.scheme() != QLatin1String("http")))
        return CredentialError::InvalidServer;
    if (credentials.username.isEmpty()
        || (credentials.password.isEmpty() && credentials.token.isEmpty()))
        return CredentialError::MissingCredentials;
    return CredentialError::None;
}

bool LoginAttempt::start(const BackendLoginData& credentials)
{
    if (_state != State::Idle || !_candidate || _candidate->loggedIn()
        || validate(credentials) != CredentialError::None)
        return false;

    _state = State::InProgress;
    const QPointer<LoginAttempt> guard(this);
    emit started();
    if (!guard || !inProgress() || !_candidate)
        return false;

    const QString loginName = credentials.username;
    _candidate->login(credentials, [guard, loginName](const QString& token) {
        if (!guard || !guard->inProgress())
            return;
        const bool success = !token.isEmpty();
        guard->_state = success ? State::Succeeded : State::Idle;
        if (success)
            emit guard->authenticated(loginName);
        else
            emit guard->failed();
    });
    return true;
}

void LoginAttempt::cancel()
{
    if (!inProgress())
        return;
    _state = State::Idle;
    // Backend invalidates its HTTP generation before aborting outstanding
    // replies. A cancelled attempt cannot complete a subsequent login.
    if (_candidate)
        _candidate->cancelPendingLogin();
}

} // namespace Mattermost
